/// @file spi_channel_adapter.cpp
/// @brief Adapter implementation for HW SPI controllers

#include "fl/channels/adapters/spi_channel_adapter.h"
#include "fl/log/log.h"
#include "fl/math/transposition.h"
#include "fl/stl/cstring.h"  // For memcpy
#include "fl/stl/limits.h"
#include "fl/stl/optional.h"
#include "fl/channels/config.h"  // For SpiChipsetConfig
// IWYU pragma: begin_keep
#include "platforms/shared/spi_hw_1.h"  // For SpiHw1::Config // ok platform headers
#include "platforms/shared/spi_hw_2.h"  // For SpiHw2::Config // ok platform headers
#include "platforms/shared/spi_hw_4.h"  // For SpiHw4::Config // ok platform headers
#include "platforms/shared/spi_hw_8.h"  // For SpiHw8::Config // ok platform headers
#include "platforms/shared/spi_hw_16.h"  // For SpiHw16::Config // ok platform headers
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

int SpiChannelEngineAdapter::selectControllerForClockPin(
    int clockPin, Esp32SpiBus requestedBus, size_t laneCount) FL_NO_EXCEPT {
    // Check if clock pin already assigned to a controller wide enough
    for (const auto& assignment : mClockPinAssignments) {
        if (assignment.clockPin == clockPin &&
            assignment.requestedBus == requestedBus &&
            mControllers[assignment.controllerIndex].controller->getLaneCount() >= laneCount) {
            return assignment.controllerIndex;
        }
    }

    // Find highest priority available controller that supports laneCount
    int bestIndex = -1;
    int bestPriority = -1;

    for (size_t i = 0; i < mControllers.size(); i++) {
        if (mControllers[i].controller->getLaneCount() < laneCount) {
            continue;
        }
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

    // Record or update assignment
    if (bestIndex >= 0) {
        bool updated = false;
        for (auto& assignment : mClockPinAssignments) {
            if (assignment.clockPin == clockPin && assignment.requestedBus == requestedBus) {
                assignment.controllerIndex = static_cast<size_t>(bestIndex);
                updated = true;
                break;
            }
        }
        if (!updated) {
            mClockPinAssignments.push_back({clockPin, requestedBus, static_cast<size_t>(bestIndex)});
        }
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
    ControllerInfo& ctrl, int clockPin, fl::span<const i16> dataPins,
    u32 clockSpeedHz) FL_NO_EXCEPT {

    if (dataPins.empty()) {
        FL_WARN("SpiChannelEngineAdapter: No data pins provided for " << ctrl.name);
        return false;
    }

    if (ctrl.isInitialized) {
        bool pinsMatch = !ctrl.assignedClockPins.empty() &&
                         ctrl.assignedClockPins[0] == clockPin &&
                         ctrl.configuredClockSpeedHz == clockSpeedHz &&
                         ctrl.configuredDataPins.size() == dataPins.size();
        if (pinsMatch) {
            for (size_t i = 0; i < dataPins.size(); ++i) {
                if (ctrl.configuredDataPins[i] != dataPins[i]) {
                    pinsMatch = false;
                    break;
                }
            }
        }
        if (pinsMatch) {
            return true;
        }
        ctrl.controller->end();
        ctrl.isInitialized = false;
        ctrl.assignedClockPins.clear();
        ctrl.configuredDataPins.clear();
    }

    // Initialize controller based on lane count
    const u8 lanes = ctrl.controller->getLaneCount();
    if (dataPins.size() > lanes) {
        FL_WARN("SpiChannelEngineAdapter: Too many data pins (" << dataPins.size()
                << ") for " << static_cast<u16>(lanes) << "-lane controller " << ctrl.name);
        return false;
    }

    if (clockPin < -1 || clockPin > 127) {
        FL_WARN("SpiChannelEngineAdapter: Clock pin out of range (" << clockPin << ")");
        return false;
    }
    for (i16 pin : dataPins) {
        if (pin < -1 || pin > 127) {
            FL_WARN("SpiChannelEngineAdapter: Data pin out of range (" << pin << ")");
            return false;
        }
    }

    auto pinAsI8 = [&](size_t idx) -> i8 {
        if (idx >= dataPins.size()) {
            return -1;
        }
        return static_cast<i8>(dataPins[idx]);
    };

    const u8 busNum = static_cast<u8>(ctrl.controller->getBusId());
    bool beginOk = false;

    if (lanes == 1) {
        SpiHw1::Config config;
        config.bus_num = busNum;
        config.clock_pin = static_cast<i8>(clockPin);
        config.data_pin = pinAsI8(0);
        config.clock_speed_hz = clockSpeedHz;
        config.max_transfer_sz = 65536;
        beginOk = ctrl.controller->begin(&config);
    } else if (lanes == 2) {
        SpiHw2::Config config;
        config.bus_num = busNum;
        config.clock_pin = static_cast<i8>(clockPin);
        config.data0_pin = pinAsI8(0);
        config.data1_pin = pinAsI8(1);
        config.clock_speed_hz = clockSpeedHz;
        config.max_transfer_sz = 65536;
        beginOk = ctrl.controller->begin(&config);
    } else if (lanes == 4) {
        SpiHw4::Config config;
        config.bus_num = busNum;
        config.clock_pin = static_cast<i8>(clockPin);
        config.data0_pin = pinAsI8(0);
        config.data1_pin = pinAsI8(1);
        config.data2_pin = pinAsI8(2);
        config.data3_pin = pinAsI8(3);
        config.clock_speed_hz = clockSpeedHz;
        config.max_transfer_sz = 65536;
        beginOk = ctrl.controller->begin(&config);
    } else if (lanes == 8) {
        SpiHw8::Config config;
        config.bus_num = busNum;
        config.clock_pin = static_cast<i8>(clockPin);
        config.data0_pin = pinAsI8(0);
        config.data1_pin = pinAsI8(1);
        config.data2_pin = pinAsI8(2);
        config.data3_pin = pinAsI8(3);
        config.data4_pin = pinAsI8(4);
        config.data5_pin = pinAsI8(5);
        config.data6_pin = pinAsI8(6);
        config.data7_pin = pinAsI8(7);
        config.clock_speed_hz = clockSpeedHz;
        config.max_transfer_sz = 65536;
        beginOk = ctrl.controller->begin(&config);
    } else if (lanes == 16) {
        SpiHw16::Config config;
        config.bus_num = busNum;
        config.clock_pin = static_cast<i8>(clockPin);
        config.data0_pin = pinAsI8(0);
        config.data1_pin = pinAsI8(1);
        config.data2_pin = pinAsI8(2);
        config.data3_pin = pinAsI8(3);
        config.data4_pin = pinAsI8(4);
        config.data5_pin = pinAsI8(5);
        config.data6_pin = pinAsI8(6);
        config.data7_pin = pinAsI8(7);
        config.data8_pin = pinAsI8(8);
        config.data9_pin = pinAsI8(9);
        config.data10_pin = pinAsI8(10);
        config.data11_pin = pinAsI8(11);
        config.data12_pin = pinAsI8(12);
        config.data13_pin = pinAsI8(13);
        config.data14_pin = pinAsI8(14);
        config.data15_pin = pinAsI8(15);
        config.clock_speed_hz = clockSpeedHz;
        config.max_transfer_sz = 65536;
        beginOk = ctrl.controller->begin(&config);
    } else {
        FL_WARN("SpiChannelEngineAdapter: Unsupported lane count "
                << static_cast<u16>(lanes) << " for " << ctrl.name);
        return false;
    }

    if (!beginOk) {
        FL_WARN("SpiChannelEngineAdapter: Failed to initialize " << ctrl.name);
        return false;
    }

    ctrl.isInitialized = true;
    ctrl.configuredDataPins.assign(dataPins.begin(), dataPins.end());
    ctrl.configuredClockSpeedHz = clockSpeedHz;
    ctrl.assignedClockPins.push_back(clockPin);

    FL_DBG("SpiChannelEngineAdapter: Initialized " << ctrl.name
           << " (" << static_cast<u16>(lanes) << "-lane) with clock pin " << clockPin);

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

    auto maxLanesForBus = [&](Esp32SpiBus requestedBus) -> size_t {
        size_t maxLanes = 1;
        for (const auto& ctrl : mControllers) {
            if (!ctrl.controller) {
                continue;
            }
            if (requestedBus != Esp32SpiBus::AUTO &&
                ctrl.controller->getBusId() != static_cast<i32>(requestedBus)) {
                continue;
            }
            if (ctrl.controller->getLaneCount() > maxLanes) {
                maxLanes = ctrl.controller->getLaneCount();
            }
        }
        return maxLanes;
    };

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
        const size_t maxLanes = maxLanesForBus(spiConfig.spiBus);

        // Preserve enqueue order when the same host alternates configurations.
        if (!groups.empty()) {
            ClockPinGroup& last = groups.back();
            if (last.clockPin == clockPin &&
                last.clockSpeedHz == clockSpeedHz &&
                last.requestedBus == spiConfig.spiBus) {
                if (maxLanes == 1) {
                    if (!last.dataPins.empty() && last.dataPins[0] == dataPin) {
                        last.channels.push_back(channel);
                        continue;
                    }
                } else if (last.channels.size() < maxLanes) {
                    bool duplicatePin = false;
                    for (i16 existingPin : last.dataPins) {
                        if (existingPin == static_cast<i16>(dataPin)) {
                            duplicatePin = true;
                            break;
                        }
                    }
                    if (!duplicatePin) {
                        last.dataPins.push_back(static_cast<i16>(dataPin));
                        last.channels.push_back(channel);
                        continue;
                    }
                }
            }
        }

        ClockPinGroup newGroup;
        newGroup.clockPin = clockPin;
        newGroup.dataPins.push_back(static_cast<i16>(dataPin));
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

    // Extract clock pin and data pins from channels in this batch
    const auto& chipset = channels[0]->getChipset();
    if (!chipset.is<SpiChipsetConfig>()) {
        FL_WARN("SpiChannelEngineAdapter: Non-SPI chipset in transmitBatch");
        return false;
    }

    const SpiChipsetConfig& spiConfig = chipset.get<SpiChipsetConfig>();
    int clockPin = spiConfig.clockPin;

    fl::vector<i16> dataPins;
    dataPins.reserve(channels.size());
    for (const auto& ch : channels) {
        if (ch) {
            dataPins.push_back(static_cast<i16>(ch->getPin()));
        }
    }
    if (dataPins.empty()) {
        return true;
    }

    // Select controller for this clock pin and lane count
    int controllerIndex = selectControllerForClockPin(clockPin, spiConfig.spiBus, dataPins.size());
    if (controllerIndex < 0) {
        FL_WARN("SpiChannelEngineAdapter: No available controller for clock pin " << clockPin);
        return false;
    }

    ControllerInfo& ctrl = mControllers[controllerIndex];
    const u8 lanes = ctrl.controller->getLaneCount();

    // For single-lane controllers, initialize with first data pin (all channels share it)
    fl::span<const i16> allDataPins(dataPins);
    fl::span<const i16> initDataPins = (lanes == 1)
        ? allDataPins.subspan(0, 1)
        : allDataPins;

    // Initialize controller if needed
    if (!initializeControllerIfNeeded(ctrl, clockPin, initDataPins,
                                      spiConfig.timing.clock_hz)) {
        return false;
    }

    if (lanes > 1) {
        // Multi-lane parallel SPI transmission (SpiHw2/4/8/16): bit-interleave
        // all channels in this batch into a single DMA buffer.
        size_t maxLen = 0;
        for (const auto& channel : channels) {
            if (channel && channel->getData().size() > maxLen) {
                maxLen = channel->getData().size();
            }
        }
        if (maxLen == 0) {
            FL_WARN("SpiChannelEngineAdapter: Empty multi-lane channel data");
            return true;
        }
        if (maxLen > fl::numeric_limits<size_t>::max() / lanes) {
            FL_WARN("SpiChannelEngineAdapter: Multi-lane DMA size overflow");
            return false;
        }

        const size_t totalBytes = maxLen * lanes;
        for (const auto& channel : channels) {
            if (channel) {
                channel->setInUse(true);
            }
        }

        auto releaseAll = [&]() {
            for (const auto& channel : channels) {
                if (channel) {
                    channel->setInUse(false);
                }
            }
        };

        DMABuffer dmaBuffer = ctrl.controller->acquireDMABuffer(totalBytes);
        if (!dmaBuffer.ok()) {
            FL_WARN("SpiChannelEngineAdapter: Failed to acquire multi-lane DMA buffer (error "
                    << static_cast<i32>(dmaBuffer.error()) << ")");
            releaseAll();
            return false;
        }

        fl::span<u8> buffer = dmaBuffer.data();
        if (buffer.size() < totalBytes) {
            FL_WARN("SpiChannelEngineAdapter: Multi-lane DMA buffer too small ("
                    << buffer.size() << " < " << totalBytes << ")");
            releaseAll();
            return false;
        }

        fl::span<u8> outSpan(buffer.data(), totalBytes);
        const char* transposeError = nullptr;
        bool transposed = false;

        if (lanes == 2) {
            fl::optional<SPITransposer::LaneData> lane0, lane1;
            if (channels.size() > 0 && channels[0]) {
                lane0 = SPITransposer::LaneData{channels[0]->getData(), fl::span<const u8>()};
            }
            if (channels.size() > 1 && channels[1]) {
                lane1 = SPITransposer::LaneData{channels[1]->getData(), fl::span<const u8>()};
            }
            transposed = SPITransposer::transpose2(lane0, lane1, outSpan, &transposeError);
        } else if (lanes == 4) {
            fl::optional<SPITransposer::LaneData> laneArr[4];
            for (size_t i = 0; i < channels.size() && i < 4; ++i) {
                if (channels[i]) {
                    laneArr[i] = SPITransposer::LaneData{channels[i]->getData(), fl::span<const u8>()};
                }
            }
            transposed = SPITransposer::transpose4(laneArr[0], laneArr[1], laneArr[2], laneArr[3],
                                                   outSpan, &transposeError);
        } else if (lanes == 8) {
            fl::optional<SPITransposer::LaneData> laneArr[8];
            for (size_t i = 0; i < channels.size() && i < 8; ++i) {
                if (channels[i]) {
                    laneArr[i] = SPITransposer::LaneData{channels[i]->getData(), fl::span<const u8>()};
                }
            }
            transposed = SPITransposer::transpose8(laneArr, outSpan, &transposeError);
        } else if (lanes == 16) {
            fl::optional<SPITransposer::LaneData> laneArr[16];
            for (size_t i = 0; i < channels.size() && i < 16; ++i) {
                if (channels[i]) {
                    laneArr[i] = SPITransposer::LaneData{channels[i]->getData(), fl::span<const u8>()};
                }
            }
            transposed = SPITransposer::transpose16(laneArr, outSpan, &transposeError);
        }

        if (!transposed) {
            FL_WARN("SpiChannelEngineAdapter: Multi-lane transpose failed: "
                    << (transposeError ? transposeError : "unknown error"));
            releaseAll();
            return false;
        }

        if (!ctrl.controller->transmit(TransmitMode::ASYNC)) {
            FL_WARN("SpiChannelEngineAdapter: Multi-lane transmission failed");
            releaseAll();
            return false;
        }

        if (!ctrl.controller->waitComplete(1000)) {
            FL_WARN("SpiChannelEngineAdapter: Multi-lane transmission timeout");
            return false;
        }

        FL_DBG("SpiChannelEngineAdapter: Multi-lane batch transmission complete");
        return true;
    }

    // Single-lane transmission using selected controller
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
