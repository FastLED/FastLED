/// @file spi_channel_adapter.cpp
/// @brief Adapter implementation for HW SPI controllers

#include "fl/channels/adapters/spi_channel_adapter.h"
#include "fl/log/log.h"
#include "fl/stl/cstring.h"  // For memcpy
#include "fl/channels/config.h"  // For SpiChipsetConfig
// IWYU pragma: begin_keep
#include "platforms/shared/spi_hw_1.h"  // For SpiHw1::Config // ok platform headers
#include "fl/stl/noexcept.h"
// IWYU pragma: end_keep

namespace fl {

// Static factory method (multi-controller version)
fl::shared_ptr<SpiChannelEngineAdapter> SpiChannelEngineAdapter::create(
    fl::vector<fl::shared_ptr<SpiHwBase>> hwControllers,
    fl::vector<int> priorities,
    fl::vector<const char*> names,
    const char* adapterName
) FL_NO_EXCEPT {
    // Validation
    if (hwControllers.empty()) {
        FL_WARN("SpiChannelEngineAdapter::create: No controllers provided");
        return nullptr;
    }

    if (hwControllers.size() != priorities.size() || hwControllers.size() != names.size()) {
        FL_WARN("SpiChannelEngineAdapter::create: Size mismatch in arguments");
        return nullptr;
    }

    if (!adapterName || adapterName[0] == '\0') {
        FL_WARN("SpiChannelEngineAdapter::create: Empty adapter name");
        return nullptr;
    }

    // Create adapter
    auto adapter = fl::make_shared<SpiChannelEngineAdapter>(adapterName);

    // Register all controllers
    for (size_t i = 0; i < hwControllers.size(); i++) {
        if (!hwControllers[i]) {
            FL_WARN("SpiChannelEngineAdapter: Null controller at index " << i);
            continue;
        }

        adapter->mControllers.emplace_back(hwControllers[i], priorities[i], names[i]);

        FL_DBG("SpiChannelEngineAdapter: Registered controller '" << names[i] << "' (priority " << priorities[i] << ", lanes: " << (static_cast<int>(hwControllers[i]->getLaneCount())) << ")");
    }

    if (adapter->mControllers.empty()) {
        FL_WARN("SpiChannelEngineAdapter: No valid controllers registered");
        return nullptr;
    }

    for (auto& ctrl : adapter->mControllers) {
        ctrl.controller->setStreamCompletionCallback(&streamCompletionThunk, adapter.get());
    }

    return adapter;
}

SpiChannelEngineAdapter::SpiChannelEngineAdapter(const char* name)
    FL_NO_EXCEPT : mName(name)
{
    // Controllers added via create() factory method
}

SpiChannelEngineAdapter::~SpiChannelEngineAdapter() FL_NO_EXCEPT {
    FL_DBG("SpiChannelEngineAdapter: Destructor for '" << mName << "'");

    // Clear any enqueued channels that were never transmitted so poll() can
    // reach READY instead of reporting DRAINING.
    for (auto& channel : mEnqueuedChannels) {
        if (channel) {
            channel->setInUse(false);
        }
    }
    mEnqueuedChannels.clear();

    // Bounded wait for any in-flight transmissions before shutting down hardware
    if (!waitForReady()) {
        FL_ERROR("SpiChannelEngineAdapter: Destructor timeout waiting for READY");
    }

    // Shutdown all initialized controllers
    for (auto& ctrl : mControllers) {
        if (ctrl.controller && ctrl.controller->isInitialized()) {
            ctrl.controller->end();
        }
        if (ctrl.controller) ctrl.controller->setStreamCompletionCallback(nullptr, nullptr);
    }

    // Release any channels that remained in flight after a timeout
    for (auto& channel : mTransmittingChannels) {
        if (channel) {
            channel->setInUse(false);
        }
    }
    mTransmittingChannels.clear();
    mStreamingFrame = false;
    mNextStreamingChannel = 0;
}

int SpiChannelEngineAdapter::getPriority() const FL_NO_EXCEPT {
    int maxPriority = -1;
    for (const auto& ctrl : mControllers) {
        if (ctrl.priority > maxPriority) {
            maxPriority = ctrl.priority;
        }
    }
    return maxPriority;
}

int SpiChannelEngineAdapter::selectControllerForClockPin(int clockPin, Esp32SpiBus requestedBus) FL_NO_EXCEPT {
    // Check if clock pin already assigned
    for (const auto& assignment : mClockPinAssignments) {
        if (assignment.clockPin == clockPin && assignment.requestedBus == requestedBus) {
            return assignment.controllerIndex;
        }
    }

    // Find highest priority available controller
    int bestIndex = -1;
    int bestPriority = -1;

    for (size_t i = 0; i < mControllers.size(); i++) {
        if (requestedBus != Esp32SpiBus::AUTO &&
            mControllers[i].controller->getBusId() != static_cast<int>(requestedBus)) {
            continue;
        }
        if (requestedBus == Esp32SpiBus::AUTO &&
            !canControllerHandleClockPin(mControllers[i], clockPin)) {
            continue;
        }

        if (mControllers[i].priority > bestPriority) {
            bestIndex = i;
            bestPriority = mControllers[i].priority;
        }
    }

    // Record assignment
    if (bestIndex >= 0) {
        mClockPinAssignments.push_back({clockPin, requestedBus, static_cast<size_t>(bestIndex)});
    }

    return bestIndex;
}

bool SpiChannelEngineAdapter::canControllerHandleClockPin(
    const ControllerInfo& ctrl, int clockPin) const FL_NO_EXCEPT {

    // Uninitialized controllers can handle any pin
    if (!ctrl.isInitialized) {
        return true;
    }

    // Check if already handling this pin
    for (int assignedPin : ctrl.assignedClockPins) {
        if (assignedPin == clockPin) {
            return true;
        }
    }

    // ESP32 constraint: cannot re-initialize with different pins
    return false;
}

bool SpiChannelEngineAdapter::initializeControllerIfNeeded(
    ControllerInfo& ctrl, int clockPin, int dataPin, u32 clockSpeedHz) FL_NO_EXCEPT {

    if (ctrl.isInitialized) {
        if (!ctrl.assignedClockPins.empty() &&
            ctrl.assignedClockPins[0] == clockPin &&
            ctrl.configuredDataPin == dataPin &&
            ctrl.configuredClockSpeedHz == clockSpeedHz) {
            return true;
        }
        ctrl.controller->end();
        ctrl.isInitialized = false;
        ctrl.assignedClockPins.clear();
    }

    // Initialize controller based on lane count
    u8 lanes = ctrl.controller->getLaneCount();

    if (lanes == 1) {
        SpiHw1::Config config;
        config.bus_num = static_cast<fl::u8>(ctrl.controller->getBusId());
        config.clock_pin = clockPin;
        config.data_pin = dataPin;
        config.clock_speed_hz = clockSpeedHz;
        config.max_transfer_sz = 65536;

        if (!ctrl.controller->begin(&config)) {
            FL_WARN("SpiChannelEngineAdapter: Failed to initialize " << ctrl.name);
            return false;
        }
    } else {
        // TODO: Multi-lane initialization (SpiHw2/4/8/16)
        FL_WARN("SpiChannelEngineAdapter: Multi-lane init not yet implemented");
        return false;
    }

    ctrl.isInitialized = true;
    ctrl.configuredDataPin = dataPin;
    ctrl.configuredClockSpeedHz = clockSpeedHz;
    ctrl.assignedClockPins.push_back(clockPin);

    FL_DBG("SpiChannelEngineAdapter: Initialized " << ctrl.name << " with clock pin " << clockPin);

    return true;
}

bool SpiChannelEngineAdapter::canHandle(const ChannelDataPtr& data) const FL_NO_EXCEPT {
    if (!data) {
        return false;
    }

    // ⚠️ CRITICAL: Accept ONLY true SPI chipsets (APA102, SK9822, HD108)
    // Reject clockless chipsets (WS2812, SK6812) - those use ChannelEngineSpi or RMT
    //
    // This is the opposite of ChannelEngineSpi::canHandle(), which should be:
    //   return !data->isSpi();  // Accept clockless, reject true SPI
    //
    // Correct routing:
    //   APA102 → SpiChannelEngineAdapter (this adapter)
    //   WS2812 → ChannelEngineSpi (clockless-over-SPI) OR RMT/PARLIO
    return data->isSpi();
}

void SpiChannelEngineAdapter::enqueue(ChannelDataPtr channelData) FL_NO_EXCEPT {
    if (!channelData) {
        FL_WARN("SpiChannelEngineAdapter: Null channel data passed to enqueue()");
        return;
    }

    // Validate that we can handle this data
    if (!canHandle(channelData)) {
        FL_WARN("SpiChannelEngineAdapter: Cannot handle non-SPI channel data (chipset mismatch)");
        return;
    }

    mEnqueuedChannels.push_back(channelData);
    FL_DBG("SpiChannelEngineAdapter: Enqueued channel (total: " << mEnqueuedChannels.size() << ")");
}

void SpiChannelEngineAdapter::show() FL_NO_EXCEPT {
    if (mEnqueuedChannels.empty()) {
        if (mStreamingFrame) {
            (void)advanceStreaming();
        }
        return;
    }

    // Detach newly enqueued channels before waiting so poll() can return READY
    // once the active frame completes instead of livelocking in DRAINING.
    fl::vector<ChannelDataPtr> pending = fl::move(mEnqueuedChannels);
    mEnqueuedChannels.clear();

    if (!waitForReady()) {
        FL_WARN("SpiChannelEngineAdapter: show() timed out waiting for previous transmission; dropping frame");
        for (auto& channel : pending) {
            if (channel) {
                channel->setInUse(false);
            }
        }
        return;
    }

    FL_DBG("SpiChannelEngineAdapter: show() called with " << pending.size() << " channels");

    // Mark ALL pending channels in use upfront so deferred channels (1..N)
    // cannot be mutated while channel 0 is transmitting.
    for (auto& channel : pending) {
        if (channel) {
            channel->setInUse(true);
        }
    }

    // Move pending channels to transmitting list
    mTransmittingChannels = fl::move(pending);

    for (const auto& ctrl : mControllers) {
        if (ctrl.controller->supportsStreaming()) {
            mStreamingFrame = true;
            mNextStreamingChannel = 0;
            advanceStreaming();
            return;
        }
    }

    // Group adjacent channels with identical SPI bus configuration.
    auto groups = groupByClockPin(mTransmittingChannels);

    FL_DBG("SpiChannelEngineAdapter: Grouped into " << groups.size() << " SPI configuration groups");

    // Transmit each group sequentially
    for (size_t i = 0; i < groups.size(); i++) {
        const ClockPinGroup& group = groups[i];

        FL_DBG("SpiChannelEngineAdapter: Transmitting group with clock pin " << group.clockPin << " (" << group.channels.size() << " channels)");

        if (!transmitBatch(group.channels)) {
            FL_WARN("SpiChannelEngineAdapter: Failed to transmit batch for clock pin " << group.clockPin);
            for (const auto& channel : group.channels) {
                if (channel) {
                    channel->setInUse(false);
                }
            }
            // Continue with other groups rather than aborting entirely
        }
    }

    FL_DBG("SpiChannelEngineAdapter: show() complete");
}

IChannelDriver::DriverState SpiChannelEngineAdapter::poll() FL_NO_EXCEPT {
    if (mStreamingFrame) return advanceStreaming();
    // Check if ANY controller is busy
    bool anyBusy = false;
    for (const auto& ctrl : mControllers) {
        if (ctrl.controller && ctrl.controller->isBusy()) {
            anyBusy = true;
            break;
        }
    }

    if (anyBusy) {
        return DriverState::BUSY;
    }

    // All controllers idle - release transmitting channels
    if (!mTransmittingChannels.empty()) {
        FL_DBG("SpiChannelEngineAdapter: Releasing " << mTransmittingChannels.size() << " completed channels");

        for (const auto& channel : mTransmittingChannels) {
            if (channel) {
                channel->setInUse(false);
            }
        }
        mTransmittingChannels.clear();
    }

    // Check for draining state
    if (!mEnqueuedChannels.empty()) {
        return DriverState::DRAINING;
    }

    return DriverState::READY;
}

void SpiChannelEngineAdapter::setPollNeededCallback(PollNeededCallback callback) FL_NO_EXCEPT {
    mPollNeededCallback.set(callback);
}

void SpiChannelEngineAdapter::streamCompletionThunk(void* context) FL_NO_EXCEPT {
    static_cast<SpiChannelEngineAdapter*>(context)->mPollNeededCallback.invoke();
}

IChannelDriver::DriverState SpiChannelEngineAdapter::advanceStreaming() FL_NO_EXCEPT {
    for (const auto& ctrl : mControllers) {
        if (ctrl.controller->isBusy()) return DriverState::BUSY;
    }

    if (mNextStreamingChannel != 0) {
        const auto& previous = mTransmittingChannels[mNextStreamingChannel - 1];
        if (previous) previous->setInUse(false);
    }

    while (mNextStreamingChannel < mTransmittingChannels.size()) {
        const size_t index = mNextStreamingChannel++;
        const auto& channel = mTransmittingChannels[index];
        if (!channel) continue;
        if (!transmitBatch(fl::span<const ChannelDataPtr>(mTransmittingChannels.data() + index, 1))) {
            // Report a dropped frame even with normal errors-only logging.
            // Keep the established READY-after-failure semantics: a sticky
            // ERROR would prevent onBeginFrame() from reaching the next retry.
            FL_ERROR("SpiChannelEngineAdapter: SPI frame submission failed on pin "
                     << channel->getPin() << " (" << channel->getData().size() << " bytes)");
            channel->setInUse(false);
            continue;
        }
        for (const auto& ctrl : mControllers) {
            if (ctrl.controller->isBusy()) return DriverState::BUSY;
        }
        channel->setInUse(false);
    }

    mTransmittingChannels.clear();
    mStreamingFrame = false;
    mNextStreamingChannel = 0;
    return mEnqueuedChannels.empty() ? DriverState::READY : DriverState::DRAINING;
}

fl::vector<SpiChannelEngineAdapter::ClockPinGroup> SpiChannelEngineAdapter::groupByClockPin(
    fl::span<const ChannelDataPtr> channels
) FL_NO_EXCEPT {
    fl::vector<ClockPinGroup> groups;

    for (const auto& channel : channels) {
        if (!channel) {
            continue;
        }

        // Extract clock pin from chipset configuration
        const auto& chipset = channel->getChipset();
        if (!chipset.is<SpiChipsetConfig>()) {
            FL_WARN("SpiChannelEngineAdapter: Non-SPI chipset in groupByClockPin");
            continue;
        }

        const SpiChipsetConfig& spiConfig = chipset.get<SpiChipsetConfig>();
        int clockPin = spiConfig.clockPin;
        int dataPin = channel->getPin();
        u32 clockSpeedHz = spiConfig.timing.clock_hz;

        // Preserve enqueue order when the same host alternates configurations.
        if (!groups.empty()) {
            ClockPinGroup& last = groups.back();
            if (last.clockPin == clockPin && last.dataPin == dataPin &&
                last.clockSpeedHz == clockSpeedHz &&
                last.requestedBus == spiConfig.spiBus) {
                last.channels.push_back(channel);
                continue;
            }
        }

        ClockPinGroup newGroup;
        newGroup.clockPin = clockPin;
        newGroup.dataPin = dataPin;
        newGroup.clockSpeedHz = clockSpeedHz;
        newGroup.requestedBus = spiConfig.spiBus;
        newGroup.channels.push_back(channel);
        groups.push_back(newGroup);
    }

    return groups;
}

bool SpiChannelEngineAdapter::transmitBatch(fl::span<const ChannelDataPtr> channels) FL_NO_EXCEPT {
    if (channels.empty()) {
        return true;
    }

    // Extract clock pin and data pin from first channel (all same in batch)
    const auto& chipset = channels[0]->getChipset();
    if (!chipset.is<SpiChipsetConfig>()) {
        FL_WARN("SpiChannelEngineAdapter: Non-SPI chipset in transmitBatch");
        return false;
    }

    const SpiChipsetConfig& spiConfig = chipset.get<SpiChipsetConfig>();
    int clockPin = spiConfig.clockPin;
    int dataPin = channels[0]->getPin();  // MOSI pin from channel config

    // Select controller for this clock pin
    int controllerIndex = selectControllerForClockPin(clockPin, spiConfig.spiBus);
    if (controllerIndex < 0) {
        FL_WARN("SpiChannelEngineAdapter: No available controller for clock pin " << clockPin);
        return false;
    }

    ControllerInfo& ctrl = mControllers[controllerIndex];

    // Initialize controller if needed
    if (!initializeControllerIfNeeded(ctrl, clockPin, dataPin,
                                      spiConfig.timing.clock_hz)) {
        return false;
    }

    // Transmit using selected controller
    for (const auto& channel : channels) {
        if (!channel) {
            continue;
        }

        // Mark channel as in use
        channel->setInUse(true);

        // Get encoded data
        const auto& data = channel->getData();
        if (data.empty()) {
            FL_WARN("SpiChannelEngineAdapter: Empty channel data");
            channel->setInUse(false);
            continue;
        }

        FL_DBG("SpiChannelEngineAdapter: Transmitting channel via " << ctrl.name << " (pin " << channel->getPin() << ", " << data.size() << " bytes)");

        if (ctrl.controller->supportsStreaming()) {
            // The backend retains or copies encoded bytes until completion.
            // advanceStreaming() submits one channel at a time, preserving
            // pin/rate changes and enqueue order without blocking show().
            if (!ctrl.controller->transmitStream(channel)) {
                channel->setInUse(false);
                return false;
            }
            return true;
        }

        // Acquire DMA buffer
        DMABuffer dmaBuffer = ctrl.controller->acquireDMABuffer(data.size());
        if (!dmaBuffer.ok()) {
            FL_WARN("SpiChannelEngineAdapter: Failed to acquire DMA buffer (error " << (static_cast<int>(dmaBuffer.error())) << ")");
            channel->setInUse(false);
            return false;
        }

        // Copy data to DMA buffer
        fl::span<u8> buffer = dmaBuffer.data();
        if (buffer.size() < data.size()) {
            FL_WARN("SpiChannelEngineAdapter: DMA buffer too small (" << buffer.size() << " < " << data.size() << ")");
            channel->setInUse(false);
            return false;
        }

        fl::memcpy(buffer.data(), data.data(), data.size());

        // Transmit (async mode for non-blocking operation)
        if (!ctrl.controller->transmit(TransmitMode::ASYNC)) {
            FL_WARN("SpiChannelEngineAdapter: Transmission failed");
            channel->setInUse(false);
            return false;
        }

        FL_DBG("SpiChannelEngineAdapter: Transmission queued successfully");
    }

    // Wait for transmission to complete (synchronous for now)
    // TODO: Make fully async by returning BUSY state and polling in poll()
    if (!ctrl.controller->waitComplete(1000)) {  // 1 second timeout
        FL_WARN("SpiChannelEngineAdapter: Transmission timeout");
        return false;
    }

    FL_DBG("SpiChannelEngineAdapter: Batch transmission complete");
    return true;
}

} // namespace fl
