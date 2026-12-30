// IWYU pragma: private

/// @file rmt5_peripheral_mock.cpp.hpp
/// @brief Mock RMT5 peripheral implementation for unit testing

// This mock is only for host testing
// Compile for stub platform testing OR non-Arduino host platforms
#include "platforms/is_platform.h"
#if defined(FASTLED_STUB_IMPL) || (!defined(ARDUINO) && (defined(FL_IS_LINUX) || defined(FL_IS_APPLE) || defined(FL_IS_WIN)))

#include "platforms/shared/mock/esp/32/drivers/rmt5_peripheral_mock.h"
#include "platforms/shared/mock/esp/32/drivers/rmt5_support_stubs.h"
#include "fl/log/log.h"
#include "fl/log/log.h"
#include "fl/stl/allocator.h"
#include "fl/stl/bit_cast.h"
#include "fl/stl/cstring.h"
#include "fl/stl/singleton.h"
#include "fl/stl/flat_map.h"

#include "fl/stl/cstdlib.h"

#ifdef ARDUINO
#include "fl/system/arduino.h"
#else
#include "platforms/stub/time_stub.h"  // For fl::micros() on host tests
#include "fl/stl/noexcept.h"
#endif

namespace fl {
namespace detail {

//=============================================================================
// Mock Channel and Encoder Data
//=============================================================================

struct MockChannel {
    int id;
    Rmt5ChannelConfig config;
    bool enabled;
    Rmt5TxDoneCallback callback;
    void* user_ctx;

    MockChannel()
 FL_NO_EXCEPT : id(0), config(), enabled(false), callback(nullptr), user_ctx(nullptr) {}
};

struct MockEncoder {
    int id;
    ChipsetTiming timing;
    u32 resolution_hz;

    MockEncoder()
 FL_NO_EXCEPT : id(0), timing(), resolution_hz(0) {}
};

//=============================================================================
// Implementation Class (internal)
//=============================================================================

/// @brief Internal implementation of Rmt5PeripheralMock
///
/// This class contains all the actual implementation details.
/// It simulates RMT5 hardware behavior for unit testing.
class Rmt5PeripheralMockImpl : public Rmt5PeripheralMock {
public:
    //=========================================================================
    // Lifecycle
    //=========================================================================

    Rmt5PeripheralMockImpl() FL_NO_EXCEPT;
    ~Rmt5PeripheralMockImpl() override;

    //=========================================================================
    // IRMT5Peripheral Interface Implementation
    //=========================================================================

    bool createTxChannel(const Rmt5ChannelConfig& config,
                         void** out_handle) FL_NO_EXCEPT override;
    bool deleteChannel(void* channel_handle) FL_NO_EXCEPT override;
    bool enableChannel(void* channel_handle) FL_NO_EXCEPT override;
    bool disableChannel(void* channel_handle) FL_NO_EXCEPT override;
    bool transmit(void* channel_handle, void* encoder_handle,
                  const u8* buffer, size_t buffer_size) FL_NO_EXCEPT override;
    bool waitAllDone(void* channel_handle, u32 timeout_ms) FL_NO_EXCEPT override;
    void* createEncoder(const ChipsetTiming& timing,
                        u32 resolution_hz) FL_NO_EXCEPT override;
    void deleteEncoder(void* encoder_handle) FL_NO_EXCEPT override;
    bool resetEncoder(void* encoder_handle) FL_NO_EXCEPT override;
    bool registerTxCallback(void* channel_handle,
                            Rmt5TxDoneCallback callback,
                            void* user_ctx) FL_NO_EXCEPT override;
    void configureLogging() FL_NO_EXCEPT override;
    bool syncCache(void* buffer, size_t size) FL_NO_EXCEPT override;
    u8* allocateDmaBuffer(size_t size) FL_NO_EXCEPT override;
    void freeDmaBuffer(u8* buffer) FL_NO_EXCEPT override;
    u32 getPinRouting(int pin) FL_NO_EXCEPT override;
    bool isPinRoutingCurrent(int pin, u32 routing) FL_NO_EXCEPT override;
    PinRebindResult rebindTxPin(void* channel_handle, int pin) FL_NO_EXCEPT override;
    void holdPin(int pin, bool hold) FL_NO_EXCEPT override;

    //=========================================================================
    // Mock-Specific API
    //=========================================================================

    void simulateTransmitDone(void* channel_handle) FL_NO_EXCEPT override;
    void setTransmitFailure(bool should_fail) FL_NO_EXCEPT override;
    void setDisableFailure(bool should_fail) FL_NO_EXCEPT override {
        mShouldFailDisable = should_fail;
    }
    void setCallbackRegistrationFailure(bool should_fail) FL_NO_EXCEPT override {
        mShouldFailCallbackRegistration = should_fail;
    }
    void setChannelDeletionFailure(bool should_fail) FL_NO_EXCEPT override {
        mShouldFailChannelDeletion = should_fail;
    }
    void setWaitFailure(bool should_fail) FL_NO_EXCEPT override {
        mShouldFailWait = should_fail;
    }
    void setEncoderCreationFailure(bool should_fail) FL_NO_EXCEPT override {
        mShouldFailEncoderCreation = should_fail;
    }
    void setMaxChannels(size_t max_channels) FL_NO_EXCEPT override;
    void setMaxSymbolsPerChannel(size_t max_symbols) FL_NO_EXCEPT override {
        mMaxSymbolsPerChannel = max_symbols;
    }
    void simulatePinReroute(int pin) FL_NO_EXCEPT override;
    void setPinRebindDisableFailure(bool should_fail) FL_NO_EXCEPT override {
        mShouldFailPinRebindDisable = should_fail;
    }
    void setPinRebindFailure(bool should_fail) FL_NO_EXCEPT override {
        mShouldFailPinRebind = should_fail;
    }
    size_t getPinRebindCount() const FL_NO_EXCEPT override;
    size_t getUnheldPinReleaseCount() const FL_NO_EXCEPT override;
    size_t getForeignPinHoldCount() const FL_NO_EXCEPT override;
    bool isPinHeld(int pin) const FL_NO_EXCEPT override;
    size_t getPinRoutingQueryCount() const FL_NO_EXCEPT override;
    const fl::vector<TransmissionRecord>& getTransmissionHistory() const FL_NO_EXCEPT override;
    void clearTransmissionHistory() FL_NO_EXCEPT override;
    fl::span<const u8> getLastTransmissionData() const FL_NO_EXCEPT override;
    size_t getChannelCount() const FL_NO_EXCEPT override;
    size_t getEncoderCount() const FL_NO_EXCEPT override;
    size_t getTransmissionCount() const FL_NO_EXCEPT override;
    bool isChannelEnabled(void* channel_handle) const FL_NO_EXCEPT override;
    size_t getEnableCount() const FL_NO_EXCEPT override;
    size_t getWaitAllDoneCount() const FL_NO_EXCEPT override;
    void reset() FL_NO_EXCEPT override;

private:
    //=========================================================================
    // Internal State
    //=========================================================================

    // Channel and encoder management (store pointers for stable references)
    fl::flat_map<int, MockChannel*> mChannels;
    fl::flat_map<int, MockEncoder*> mEncoders;
    int mNextChannelId;
    int mNextEncoderId;

    // Simulation settings
    bool mShouldFailTransmit;
    bool mShouldFailDisable = false;
    bool mShouldFailEncoderCreation = false;
    bool mShouldFailCallbackRegistration = false;
    size_t mMaxChannels;  // 0 = unlimited
    size_t mMaxSymbolsPerChannel = 0;

    // Pin routing: the channel id that owns each pin, or kOtherPeripheral
    fl::flat_map<fl::i32, u32> mPinRouting;
    bool mShouldFailWait = false;
    bool mShouldFailChannelDeletion = false;
    bool mShouldFailPinRebindDisable = false;
    bool mShouldFailPinRebind = false;
    size_t mPinRebindCount;
    size_t mUnheldPinReleaseCount = 0;
    size_t mForeignPinHoldCount = 0;
    fl::flat_map<fl::i32, bool> mPinHeld;
    size_t mPinRoutingQueryCount = 0;
    size_t mEnableCount;
    size_t mWaitAllDoneCount;
    static constexpr u32 kOtherPeripheral = 0x8000u;

    // Waveform capture
    fl::vector<TransmissionRecord> mHistory;
    size_t mTransmissionCount;

    // Helper methods
    MockChannel* findChannel(void* handle) FL_NO_EXCEPT;
    const MockChannel* findChannel(void* handle) const FL_NO_EXCEPT;
    MockEncoder* findEncoder(void* handle) FL_NO_EXCEPT;
    const MockEncoder* findEncoder(void* handle) const FL_NO_EXCEPT;
};

//=============================================================================
// Singleton Instance
//=============================================================================

Rmt5PeripheralMock& Rmt5PeripheralMock::instance() FL_NO_EXCEPT {
    return Singleton<Rmt5PeripheralMockImpl>::instance();
}

u8 RmtMemoryManager::lastTxAllocationId() const FL_NO_EXCEPT {
    return mLastTxAllocationId;
}

void RmtMemoryManager::setTxAllocationWords(fl::size words) FL_NO_EXCEPT {
    mTxAllocationWords = words;
}

fl::size RmtMemoryManager::recoveryAllocationCount() const FL_NO_EXCEPT {
    return mRecoveryAllocationCount;
}

u8 RmtMemoryManager::lastRecoveryAllocationId() const FL_NO_EXCEPT {
    return mLastRecoveryAllocationId;
}

fl::size RmtMemoryManager::lastRecoveryAllocationWords() const FL_NO_EXCEPT {
    return mLastRecoveryAllocationWords;
}

void RmtMemoryManager::recordRecoveryAllocation(u8 channel_id, fl::size words, bool is_tx) FL_NO_EXCEPT {
    ++mRecoveryAllocationCount;
    mLastRecoveryAllocationId = channel_id;
    mLastRecoveryAllocationWords = words;
    if (is_tx && mPoolEnabled) {
        releasePoolEntry(channel_id, true);
        mPoolAllocations.push_back({channel_id, words});
    }
}

//=============================================================================
// Constructor / Destructor
//=============================================================================

Rmt5PeripheralMockImpl::Rmt5PeripheralMockImpl()
 FL_NO_EXCEPT : mChannels(),
      mEncoders(),
      mNextChannelId(1),
      mNextEncoderId(1),
      mShouldFailTransmit(false),
      mMaxChannels(0),
      mPinRouting(),
      mPinRebindCount(0),
      mEnableCount(0),
      mWaitAllDoneCount(0),
      mHistory(),
      mTransmissionCount(0) {
}

Rmt5PeripheralMockImpl::~Rmt5PeripheralMockImpl() {
    // Delete all allocated channels and encoders
    for (auto pair : mChannels) {
        delete pair.second;  // ok bare allocation
    }
    for (auto pair : mEncoders) {
        delete pair.second;  // ok bare allocation
    }
}

//=============================================================================
// Helper Methods
//=============================================================================

MockChannel* Rmt5PeripheralMockImpl::findChannel(void* handle) FL_NO_EXCEPT {
    if (handle == nullptr) {
        return nullptr;
    }
    intptr_t handle_as_int = fl::bit_cast<intptr_t>(handle);
    int id = static_cast<int>(handle_as_int);
    auto it = mChannels.find(id);
    if (it == mChannels.end()) {
        return nullptr;
    }
    return it->second;  // Return the stored pointer directly
}

const MockChannel* Rmt5PeripheralMockImpl::findChannel(void* handle) const FL_NO_EXCEPT {
    if (handle == nullptr) {
        return nullptr;
    }
    int id = fl::bit_cast<intptr_t>(handle);
    auto it = mChannels.find(id);
    if (it == mChannels.end()) {
        return nullptr;
    }
    return it->second;  // Return the stored pointer directly
}

MockEncoder* Rmt5PeripheralMockImpl::findEncoder(void* handle) FL_NO_EXCEPT {
    if (handle == nullptr) {
        return nullptr;
    }
    int id = fl::bit_cast<intptr_t>(handle);
    auto it = mEncoders.find(id);
    if (it == mEncoders.end()) {
        return nullptr;
    }
    return it->second;  // Return the stored pointer directly
}

const MockEncoder* Rmt5PeripheralMockImpl::findEncoder(void* handle) const FL_NO_EXCEPT {
    if (handle == nullptr) {
        return nullptr;
    }
    int id = fl::bit_cast<intptr_t>(handle);
    auto it = mEncoders.find(id);
    if (it == mEncoders.end()) {
        return nullptr;
    }
    return it->second;  // Return the stored pointer directly
}

//=============================================================================
// Channel Lifecycle Methods
//=============================================================================

bool Rmt5PeripheralMockImpl::createTxChannel(const Rmt5ChannelConfig& config,
                                               void** out_handle) FL_NO_EXCEPT {
    if (out_handle == nullptr) {
        FL_WARN("Rmt5PeripheralMock: out_handle is nullptr");
        return false;
    }

    // Validate config
    if (config.gpio_num < 0) {
        FL_WARN("Rmt5PeripheralMock: Invalid GPIO pin: " << config.gpio_num);
        return false;
    }
    if (mMaxChannels != 0 && mChannels.size() >= mMaxChannels) {
        FL_DBG("RMT5_MOCK: TX channel limit reached (" << mMaxChannels << ")");
        return false;
    }

    if (mMaxSymbolsPerChannel != 0 && config.mem_block_symbols > mMaxSymbolsPerChannel) {
        return false;
    }

    // Create mock channel
    int channel_id = mNextChannelId++;
    MockChannel* channel = new MockChannel();  // ok bare allocation
    channel->id = channel_id;
    channel->config = config;
    channel->enabled = false;
    channel->callback = nullptr;
    channel->user_ctx = nullptr;

    if (!mChannels.try_set(channel_id, channel)) {
        delete channel; // ok bare allocation
        return false;
    }
    if (!mPinRouting.try_set(config.gpio_num, static_cast<u32>(channel_id))) {
        mChannels.erase(channel_id);
        delete channel; // ok bare allocation
        return false;
    }

    // Return opaque handle
    *out_handle = fl::bit_cast<void*>(static_cast<intptr_t>(channel_id));

    FL_DBG("RMT5_MOCK: Created TX channel " << channel_id << " on GPIO " << config.gpio_num << " (DMA: " << config.with_dma << ") handle=" << (*out_handle));

    return true;
}

bool Rmt5PeripheralMockImpl::deleteChannel(void* channel_handle) FL_NO_EXCEPT {
    MockChannel* channel = findChannel(channel_handle);
    if (channel == nullptr) {
        FL_WARN("Rmt5PeripheralMock: Invalid channel handle");
        return false;
    }

    if (mShouldFailChannelDeletion) {
        return false;
    }

    // ESP-IDF rmt_del_channel() rejects a channel that is still enabled
    // (ESP_ERR_INVALID_STATE).
    if (channel->enabled) {
        FL_WARN("Rmt5PeripheralMock: deleteChannel on an enabled channel");
        return false;
    }

    if (!isPinHeld(channel->config.gpio_num)) {
        ++mUnheldPinReleaseCount;
    }
    int id = channel->id;
    delete channel;  // Free the allocated memory  // ok bare allocation
    mChannels.erase(id);

    FL_DBG("RMT5_MOCK: Deleted channel " << id);
    return true;
}

bool Rmt5PeripheralMockImpl::enableChannel(void* channel_handle) FL_NO_EXCEPT {
    MockChannel* channel = findChannel(channel_handle);
    if (channel == nullptr) {
        FL_WARN("Rmt5PeripheralMock: Invalid channel handle");
        return false;
    }

    // ESP-IDF rmt_enable() rejects an already-enabled channel
    // (ESP_ERR_INVALID_STATE).
    if (channel->enabled) {
        FL_WARN("Rmt5PeripheralMock: enableChannel on an enabled channel");
        return false;
    }

    channel->enabled = true;
    mEnableCount++;
    FL_DBG("RMT5_MOCK: Enabled channel " << channel->id);
    return true;
}

bool Rmt5PeripheralMockImpl::disableChannel(void* channel_handle) FL_NO_EXCEPT {
    MockChannel* channel = findChannel(channel_handle);
    if (channel == nullptr) {
        FL_WARN("Rmt5PeripheralMock: Invalid channel handle");
        return false;
    }

    if (mShouldFailDisable) {
        return false;
    }
    channel->enabled = false;
    FL_DBG("RMT5_MOCK: Disabled channel " << channel->id);
    return true;
}

//=============================================================================
// Transmission Methods
//=============================================================================

bool Rmt5PeripheralMockImpl::transmit(void* channel_handle, void* encoder_handle,
                                       const u8* buffer, size_t buffer_size) FL_NO_EXCEPT {
    // Error injection
    if (mShouldFailTransmit) {
        FL_WARN("Rmt5PeripheralMock: Transmit failure injected");
        return false;
    }

    MockChannel* channel = findChannel(channel_handle);
    if (channel == nullptr) {
        FL_WARN("Rmt5PeripheralMock: Invalid channel handle");
        return false;
    }

    MockEncoder* encoder = findEncoder(encoder_handle);
    if (encoder == nullptr) {
        FL_WARN("Rmt5PeripheralMock: Invalid encoder handle");
        return false;
    }

    if (buffer == nullptr || buffer_size == 0) {
        FL_WARN("Rmt5PeripheralMock: Invalid buffer");
        return false;
    }

    if (!channel->enabled) {
        FL_WARN("Rmt5PeripheralMock: Channel not enabled");
        return false;
    }

    // Capture transmission data
    TransmissionRecord record;
    record.buffer_copy.resize(buffer_size);
    fl::memcpy(record.buffer_copy.data(), buffer, buffer_size);
    record.buffer_size = buffer_size;
    record.gpio_pin = channel->config.gpio_num;
    record.timing = encoder->timing;
    record.resolution_hz = encoder->resolution_hz;
    record.used_dma = channel->config.with_dma;
    record.mem_block_symbols = channel->config.mem_block_symbols;
    record.channel_count = mChannels.size();

    #ifdef ARDUINO
    record.timestamp_us = fl::micros();
    #else
    record.timestamp_us = stub::fl::micros();
    #endif

    mHistory.push_back(record);
    mTransmissionCount++;

    FL_DBG("RMT5_MOCK: Transmitted " << buffer_size << " bytes on channel " << channel->id << " (pin " << channel->config.gpio_num << ")");

    return true;
}

bool Rmt5PeripheralMockImpl::waitAllDone(void* channel_handle, u32 timeout_ms) FL_NO_EXCEPT {
    (void)timeout_ms;  // Mock always returns immediately
    mWaitAllDoneCount++;

    MockChannel* channel = findChannel(channel_handle);
    if (channel == nullptr) {
        FL_WARN("Rmt5PeripheralMock: Invalid channel handle");
        return false;
    }

    FL_DBG("RMT5_MOCK: Wait all done for channel " << channel->id);
    return !mShouldFailWait;
}

//=============================================================================
// ISR Callback Registration
//=============================================================================

bool Rmt5PeripheralMockImpl::registerTxCallback(void* channel_handle,
                                                 Rmt5TxDoneCallback callback,
                                                 void* user_ctx) FL_NO_EXCEPT {
    MockChannel* channel = findChannel(channel_handle);
    if (channel == nullptr) {
        FL_WARN("Rmt5PeripheralMock: Invalid channel handle");
        return false;
    }

    if (mShouldFailCallbackRegistration) {
        return false;
    }

    channel->callback = callback;
    channel->user_ctx = user_ctx;

    FL_DBG("RMT5_MOCK: Registered TX callback for channel " << channel->id);
    return true;
}

//=============================================================================
// Platform Configuration
//=============================================================================

void Rmt5PeripheralMockImpl::configureLogging() FL_NO_EXCEPT {
    // Mock implementation: No-op (host platforms don't have ESP-IDF logging)
    FL_DBG("RMT5_MOCK: Logging configuration (no-op on mock platform)");
}

bool Rmt5PeripheralMockImpl::syncCache(void* buffer, size_t size) FL_NO_EXCEPT {
    // Mock implementation: No-op (host platforms don't have DMA or cache sync)
    (void)buffer;
    (void)size;
    FL_DBG("RMT5_MOCK: Cache sync (no-op on mock platform)");
    return true;  // Always succeeds
}

//=============================================================================
// Encoder Management
//=============================================================================

void* Rmt5PeripheralMockImpl::createEncoder(const ChipsetTiming& timing,
                                              u32 resolution_hz) FL_NO_EXCEPT {
    if (mShouldFailEncoderCreation) {
        return nullptr;
    }

    // Create mock encoder
    int encoder_id = mNextEncoderId++;
    MockEncoder* encoder = new MockEncoder();  // ok bare allocation
    encoder->id = encoder_id;
    encoder->timing = timing;
    encoder->resolution_hz = resolution_hz;

    if (!mEncoders.try_set(encoder_id, encoder)) {
        delete encoder; // ok bare allocation
        return nullptr;
    }

    // Return opaque handle
    void* handle = fl::bit_cast<void*>(static_cast<intptr_t>(encoder_id));

    FL_DBG("RMT5_MOCK: Created encoder " << encoder_id << " (resolution: " << resolution_hz << " Hz)");

    return handle;
}

void Rmt5PeripheralMockImpl::deleteEncoder(void* encoder_handle) FL_NO_EXCEPT {
    MockEncoder* encoder = findEncoder(encoder_handle);
    if (encoder == nullptr) {
        return;  // Safe no-op
    }

    int id = encoder->id;
    delete encoder;  // Free the allocated memory  // ok bare allocation
    mEncoders.erase(id);

    FL_DBG("RMT5_MOCK: Deleted encoder " << id);
}

bool Rmt5PeripheralMockImpl::resetEncoder(void* encoder_handle) FL_NO_EXCEPT {
    MockEncoder* encoder = findEncoder(encoder_handle);
    if (encoder == nullptr) {
        FL_WARN("Rmt5PeripheralMock: Invalid encoder handle");
        return false;
    }

    // Mock implementation: Encoder reset is a no-op (mock encoder has no state machine)
    FL_DBG("RMT5_MOCK: Reset encoder " << encoder->id);
    return true;  // Always succeeds
}

//=============================================================================
// DMA Memory Management
//=============================================================================

u8* Rmt5PeripheralMockImpl::allocateDmaBuffer(size_t size) FL_NO_EXCEPT {
    if (size == 0) {
        FL_WARN("Rmt5PeripheralMock: Cannot allocate zero-size buffer");
        return nullptr;
    }

    // Round up to 64-byte alignment
    const size_t alignment = 64;
    size_t aligned_size = (size + alignment - 1) & ~(alignment - 1);

    // Allocate aligned memory
    u8* buffer = static_cast<u8*>(fl::aligned_alloc(alignment, aligned_size));

    if (buffer == nullptr) {
        FL_WARN("Rmt5PeripheralMock: Failed to allocate DMA buffer (" << aligned_size << " bytes)");
        return nullptr;
    }

    FL_DBG("RMT5_MOCK: Allocated DMA buffer (" << aligned_size << " bytes)");
    return buffer;
}

void Rmt5PeripheralMockImpl::freeDmaBuffer(u8* buffer) FL_NO_EXCEPT {
    if (buffer == nullptr) {
        return;  // Safe no-op
    }

    fl::aligned_free(buffer);

    FL_DBG("RMT5_MOCK: Freed DMA buffer");
}

u32 Rmt5PeripheralMockImpl::getPinRouting(int pin) FL_NO_EXCEPT {
    ++mPinRoutingQueryCount;
    auto it = mPinRouting.find(pin);
    return it == mPinRouting.end() ? kPinRoutingUnknown : it->second;
}

IRMT5Peripheral::PinRebindResult Rmt5PeripheralMockImpl::rebindTxPin(void* channel_handle, int pin) FL_NO_EXCEPT {
    MockChannel* channel = findChannel(channel_handle);
    if (channel == nullptr || pin < 0) {
        return PinRebindResult::Failed;
    }
    // Like the ESP implementation: rmt_tx_switch_gpio() needs a disabled
    // channel, so the rebind leaves it disabled.
    if (mShouldFailPinRebindDisable) {
        return PinRebindResult::Failed;
    }
    channel->enabled = false;
    if (mShouldFailPinRebind) {
        return PinRebindResult::Disabled;
    }
    if (!mPinRouting.try_set(pin, static_cast<u32>(channel->id))) return PinRebindResult::Disabled;
    if (channel->config.gpio_num != pin && !isPinHeld(channel->config.gpio_num)) {
        ++mUnheldPinReleaseCount;
    }
    channel->config.gpio_num = pin;
    mPinRebindCount++;
    return PinRebindResult::Rebound;
}

bool Rmt5PeripheralMockImpl::isPinRoutingCurrent(int pin, u32 routing) FL_NO_EXCEPT {
    auto it = mPinRouting.find(pin);
    return it != mPinRouting.end() && it->second == routing;
}

//=============================================================================
// Mock-Specific API
//=============================================================================

void Rmt5PeripheralMockImpl::simulateTransmitDone(void* channel_handle) FL_NO_EXCEPT {
    MockChannel* channel = findChannel(channel_handle);
    if (channel == nullptr) {
        FL_WARN("Rmt5PeripheralMock: Invalid channel handle");
        return;
    }

    if (channel->callback == nullptr) {
        FL_DBG("RMT5_MOCK: No callback registered for channel " << channel->id);
        return;
    }

    FL_DBG("RMT5_MOCK: Triggering TX callback for channel " << channel->id);
    // Pass nullptr for event_data (matches ESP-IDF behavior for simple transmissions)
    channel->callback(channel_handle, nullptr, channel->user_ctx);
}

void Rmt5PeripheralMockImpl::setTransmitFailure(bool should_fail) FL_NO_EXCEPT {
    mShouldFailTransmit = should_fail;
    FL_DBG("RMT5_MOCK: Transmit failure " << ((should_fail ? "enabled" : "disabled")));
}

void Rmt5PeripheralMockImpl::setMaxChannels(size_t max_channels) FL_NO_EXCEPT {
    mMaxChannels = max_channels;
}

void Rmt5PeripheralMockImpl::simulatePinReroute(int pin) FL_NO_EXCEPT {
    if (!mPinRouting.try_set(pin, kOtherPeripheral)) return;
}

void Rmt5PeripheralMockImpl::holdPin(int pin, bool hold) FL_NO_EXCEPT {
    if (!mPinHeld.try_set(pin, hold)) return;
    if (hold && isPinRoutingCurrent(pin, kOtherPeripheral)) {
        ++mForeignPinHoldCount;
    }
}

size_t Rmt5PeripheralMockImpl::getUnheldPinReleaseCount() const FL_NO_EXCEPT {
    return mUnheldPinReleaseCount;
}

size_t Rmt5PeripheralMockImpl::getForeignPinHoldCount() const FL_NO_EXCEPT {
    return mForeignPinHoldCount;
}

bool Rmt5PeripheralMockImpl::isPinHeld(int pin) const FL_NO_EXCEPT {
    auto it = mPinHeld.find(pin);
    return it != mPinHeld.end() && it->second;
}

size_t Rmt5PeripheralMockImpl::getPinRebindCount() const FL_NO_EXCEPT {
    return mPinRebindCount;
}

size_t Rmt5PeripheralMockImpl::getPinRoutingQueryCount() const FL_NO_EXCEPT {
    return mPinRoutingQueryCount;
}

size_t Rmt5PeripheralMockImpl::getEnableCount() const FL_NO_EXCEPT {
    return mEnableCount;
}

size_t Rmt5PeripheralMockImpl::getWaitAllDoneCount() const FL_NO_EXCEPT {
    return mWaitAllDoneCount;
}

const fl::vector<Rmt5PeripheralMock::TransmissionRecord>&
Rmt5PeripheralMockImpl::getTransmissionHistory() const FL_NO_EXCEPT {
    return mHistory;
}

void Rmt5PeripheralMockImpl::clearTransmissionHistory() FL_NO_EXCEPT {
    mHistory.clear();
    FL_DBG("RMT5_MOCK: Cleared transmission history");
}

fl::span<const u8> Rmt5PeripheralMockImpl::getLastTransmissionData() const FL_NO_EXCEPT {
    if (mHistory.empty()) {
        return fl::span<const u8>();
    }
    const auto& last = mHistory.back();
    return last.buffer_copy;
}

size_t Rmt5PeripheralMockImpl::getChannelCount() const FL_NO_EXCEPT {
    return mChannels.size();
}

size_t Rmt5PeripheralMockImpl::getEncoderCount() const FL_NO_EXCEPT {
    return mEncoders.size();
}

size_t Rmt5PeripheralMockImpl::getTransmissionCount() const FL_NO_EXCEPT {
    return mTransmissionCount;
}

bool Rmt5PeripheralMockImpl::isChannelEnabled(void* channel_handle) const FL_NO_EXCEPT {
    const MockChannel* channel = findChannel(channel_handle);
    if (channel == nullptr) {
        return false;
    }
    return channel->enabled;
}

void Rmt5PeripheralMockImpl::reset() FL_NO_EXCEPT {
    mShouldFailCallbackRegistration = false;
    mShouldFailChannelDeletion = false;
    mShouldFailWait = false;
    // Delete all allocated channels
    for (auto pair : mChannels) {
        delete pair.second;  // ok bare allocation
    }
    mChannels.clear();

    // Delete all allocated encoders
    for (auto pair : mEncoders) {
        delete pair.second;  // ok bare allocation
    }
    mEncoders.clear();

    mHistory.clear();
    mNextChannelId = 1;
    mNextEncoderId = 1;
    mShouldFailTransmit = false;
    mShouldFailDisable = false;
    mShouldFailEncoderCreation = false;
    mMaxChannels = 0;
    mMaxSymbolsPerChannel = 0;
    mPinRouting.clear();
    mForeignPinHoldCount = 0;
    mShouldFailPinRebindDisable = false;
    mShouldFailPinRebind = false;
    mPinRebindCount = 0;
    mUnheldPinReleaseCount = 0;
    mPinHeld.clear();
    mPinRoutingQueryCount = 0;
    mEnableCount = 0;
    mWaitAllDoneCount = 0;
    mTransmissionCount = 0;

    FL_DBG("RMT5_MOCK: Reset to initial state");
}

} // namespace detail
} // namespace fl

#endif // FASTLED_STUB_IMPL || host platform
