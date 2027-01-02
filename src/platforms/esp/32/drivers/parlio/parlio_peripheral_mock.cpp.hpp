// IWYU pragma: private

/// @file parlio_peripheral_mock.cpp
/// @brief Mock PARLIO peripheral implementation for unit testing
///
/// Fully synchronous mock - no threads, no real-time delays.
/// transmit() immediately fires the ISR callback.
/// delay()/delayMicroseconds() are instant (advance simulated time).

#include "platforms/is_platform.h"
#if defined(FASTLED_STUB_IMPL) || (!defined(ARDUINO) && (defined(FL_IS_LINUX) || defined(FL_IS_APPLE) || defined(FL_IS_WIN)))

#include "platforms/esp/32/drivers/parlio/parlio_peripheral_mock.h"
#include "platforms/esp/32/drivers/parlio/parlio_engine.h"
#include "fl/log/log.h"
#include "fl/stl/allocator.h"
#include "fl/stl/cstring.h"
#include "fl/stl/singleton.h"
#include "fl/stl/map.h"
#include "fl/stl/noexcept.h"

// IWYU pragma: begin_keep
#include "fl/stl/cstdlib.h" // ok include for aligned_alloc on POSIX
// IWYU pragma: end_keep


namespace {
/// @brief Untranspose interleaved bit-parallel data to per-pin waveforms (internal helper)
fl::vector<fl::vector<fl::u8>> untransposeParlioBitstreamInternal(
    const fl::u8* transposed_data,
    size_t bit_count,
    size_t num_pins,
    fl::detail::ParlioBitPackOrder packing) FL_NO_EXCEPT {

    auto per_pin_data = fl::vector<fl::vector<fl::u8>>(num_pins);

    size_t bits_per_pin = bit_count / num_pins;
    size_t bytes_per_pin = (bits_per_pin + 7) / 8;

    if (per_pin_data.size() != num_pins) {
        return {}; // out of memory
    }

    for (size_t pin = 0; pin < num_pins; pin++) {
        per_pin_data[pin].resize(bytes_per_pin, 0);
        if (per_pin_data[pin].size() != bytes_per_pin) {
            return {}; // out of memory
        }
    }
    if ((num_pins & (num_pins - 1)) != 0) {
        return per_pin_data; // the bus is 1, 2, 4, 8 or 16 bits wide
    }

    // One clock cycle puts num_pins bits on the bus, GPIO n taking bit n of the
    // group. Below 8 bits the pack order says which group of a byte goes first
    // (diagram in ESP-IDF hal/parlio_types.h).
    const size_t groups_per_byte = num_pins < 8 ? 8 / num_pins : 1;
    for (size_t cycle = 0; cycle < bits_per_pin; cycle++) {
        for (size_t pin = 0; pin < num_pins; pin++) {
            size_t byte_idx;
            size_t bit_pos;
            if (num_pins < 8) {
                size_t group = cycle % groups_per_byte;
                if (packing == fl::detail::ParlioBitPackOrder::FL_PARLIO_MSB) {
                    group = groups_per_byte - 1 - group;
                }
                byte_idx = cycle / groups_per_byte;
                bit_pos = group * num_pins + pin;
            } else {
                byte_idx = cycle * (num_pins / 8) + pin / 8;
                bit_pos = pin % 8;
            }
            if ((transposed_data[byte_idx] >> bit_pos) & 1) {
                per_pin_data[pin][cycle / 8] |= (1 << (cycle % 8));
            }
        }
    }
    return per_pin_data;
}
} // anonymous namespace


namespace fl {
namespace detail {

//=============================================================================
// Implementation Class (internal)
//=============================================================================

/// @brief Synchronous mock PARLIO peripheral for unit testing.
/// No threads, no real delays. transmit() fires ISR callback immediately.
class ParlioPeripheralMockImpl : public ParlioPeripheralMock {
public:
    ParlioPeripheralMockImpl() FL_NO_EXCEPT;
    ~ParlioPeripheralMockImpl() override;

    // IParlioPeripheral Interface
    bool initialize(const ParlioPeripheralConfig& config) FL_NO_EXCEPT override;
    bool deinitialize() FL_NO_EXCEPT override;
    bool enable() FL_NO_EXCEPT override;
    bool disable() FL_NO_EXCEPT override;
    bool transmit(const u8* buffer, size_t bit_count, u16 idle_value) FL_NO_EXCEPT override;
    bool waitAllDone(u32 timeout_ms) FL_NO_EXCEPT override;
    bool registerTxDoneCallback(void* callback, void* user_ctx) FL_NO_EXCEPT override;
    bool setRefillCallback(void (*callback)(void*), void* user_ctx) FL_NO_EXCEPT override;
    void requestRefill() FL_NO_EXCEPT override;
    u8* allocateDmaBuffer(size_t size) FL_NO_EXCEPT override;
    void freeDmaBuffer(u8* buffer) FL_NO_EXCEPT override;
    void delay(u32 ms) FL_NO_EXCEPT override;
    void delayMicroseconds(u32 us) FL_NO_EXCEPT override;
    u32 millis() FL_NO_EXCEPT override;
    u64 getMicroseconds() FL_NO_EXCEPT override;
    void freeDmaBuffer(void* ptr) FL_NO_EXCEPT override;

    // Mock-Specific API
    void setTransmitDelay(u32 microseconds) FL_NO_EXCEPT override;
    void simulateTransmitComplete() FL_NO_EXCEPT override;
    void setTransmitFailure(bool should_fail) FL_NO_EXCEPT override;
    void setWaitFailure(bool should_fail) FL_NO_EXCEPT override;
    void setInitializeFailure(bool should_fail) FL_NO_EXCEPT override;
    void setRegisterCallbackFailure(bool should_fail) FL_NO_EXCEPT override;
    void setDmaAllocationLimit(size_t max_bytes) FL_NO_EXCEPT override;
    void setHoldTransfers(bool hold) FL_NO_EXCEPT override;
    void setRefillStall(bool stall) FL_NO_EXCEPT override;
    void setQueueEndsInTransmit(int n, u32 us, bool itself) FL_NO_EXCEPT override;
    void takePins() FL_NO_EXCEPT override { mPinsTaken = true; }
    bool ownsPins() const FL_NO_EXCEPT override { return !mPinsTaken; }
    size_t getStarvedCount() const FL_NO_EXCEPT override;
    size_t getActiveDmaAllocationCount() const FL_NO_EXCEPT override;
    size_t getBuffersBeforeRefillCallback() const FL_NO_EXCEPT override { return mBuffersBeforeRefill; }
    const fl::vector<TransmissionRecord>& getTransmissionHistory() const FL_NO_EXCEPT override;
    void clearTransmissionHistory() FL_NO_EXCEPT override;
    fl::span<const u8> getTransmissionDataForPin(int gpio_pin) const FL_NO_EXCEPT override;
    bool isInitialized() const FL_NO_EXCEPT override;
    bool isEnabled() const FL_NO_EXCEPT override;
    bool isTransmitting() const FL_NO_EXCEPT override;
    size_t getTransmitCount() const FL_NO_EXCEPT override;
    const ParlioPeripheralConfig& getConfig() const FL_NO_EXCEPT override;
    void reset() FL_NO_EXCEPT override;

private:
    // Lifecycle state
    bool mInitialized;
    bool mEnabled;
    bool mTransmitting;
    size_t mTransmitCount;
    ParlioPeripheralConfig mConfig;

    // ISR callback
    void* mCallback;
    void* mUserCtx;

    // Simulation settings
    u32 mTransmitDelayUs;
    bool mShouldFailTransmit;
    bool mShouldFailWait = false;
    bool mShouldFailInitialize = false;
    bool mShouldFailRegisterCallback = false;
    size_t mActiveDmaAllocations = 0;
    size_t mDmaAllocationLimit = 0;
    struct HeldTransfer {
        const u8* buffer;
        size_t history_index;
    };
    bool mHoldTransfers = false;
    fl::vector<HeldTransfer> mHeldTransfers;
    void (*mRefillCallback)(void*) = nullptr; // set per frame, cleared by enable()
    void* mRefillCtx = nullptr;
    bool mRefillRequested = false;
    bool mRefillSeen = false; // setRefillCallback() was called since reset()
    size_t mBuffersBeforeRefill = 0;
    bool mRefillStall = false;
    int mEndsInTransmit = 0; // counts down to 1
    u32 mEndsUs = 0;
    bool mEndsItself = false;
    bool mPinsTaken = false;
    bool mQueueRanDry = false;
    size_t mStarvedCount = 0;

    // Waveform capture
    fl::vector<TransmissionRecord> mHistory;
    fl::fl_map<int, fl::vector<u8>> mPerPinData;

    // Pending transmission count (decremented by ISR callback or simulateTransmitComplete)
    size_t mPendingTransmissions;

    // Simulated time (microseconds) — advances with delay/delayMicroseconds calls
    u64 mSimulatedTimeUs;

    // Deferred callback queue: transmit() queues callbacks, they fire after transmit returns.
    // This prevents recursive transmit→callback→transmit chains.
    size_t mDeferredCallbackCount;
    bool mFiringCallbacks;  // Re-entrancy guard

    // Re-entrancy guard for settleEngineState(), which calls
    // ParlioEngine::poll() — and poll() itself calls waitAllDone(0), which
    // can re-enter settleEngineState().
    bool mSettlingEngine;

    /// Fire the ISR callback synchronously
    void fireCallback() FL_NO_EXCEPT;
    void completeTransfer() FL_NO_EXCEPT; // the oldest held one, if any

    /// Pump all deferred callbacks (called from delay/poll points)
    void pumpDeferredCallbacks() FL_NO_EXCEPT;

    /// Drive ParlioEngine::poll() once to settle the engine's async state
    /// (mTransmitting / mStreamComplete) at a transmit boundary. See the
    /// comment in waitAllDone() for why this is needed in the
    /// post-#2992 async engine.
    void settleEngineState() FL_NO_EXCEPT;
};

//=============================================================================
// Singleton Instance
//=============================================================================

ParlioPeripheralMock& ParlioPeripheralMock::instance() FL_NO_EXCEPT {
    return Singleton<ParlioPeripheralMockImpl>::instance();
}

//=============================================================================
// Constructor / Destructor
//=============================================================================

ParlioPeripheralMockImpl::ParlioPeripheralMockImpl() FL_NO_EXCEPT
    : mInitialized(false),
      mEnabled(false),
      mTransmitting(false),
      mTransmitCount(0),
      mConfig(),
      mCallback(nullptr),
      mUserCtx(nullptr),
      mTransmitDelayUs(0),
      mShouldFailTransmit(false),
      mHistory(),
      mPerPinData(),
      mPendingTransmissions(0),
      mSimulatedTimeUs(0),
      mDeferredCallbackCount(0),
      mFiringCallbacks(false),
      mSettlingEngine(false) {
}

ParlioPeripheralMockImpl::~ParlioPeripheralMockImpl() {
}

//=============================================================================
// Lifecycle Methods
//=============================================================================

bool ParlioPeripheralMockImpl::initialize(const ParlioPeripheralConfig& config) FL_NO_EXCEPT {
    if (mShouldFailInitialize) {
        return false;
    }
    if (config.data_width == 0 || config.data_width > 16) {
        FL_WARN("ParlioPeripheralMock: Invalid data width: " << config.data_width);
        return false;
    }
    // PARLIO_LL_TX_MAX_BYTES_PER_FRAME: parlio_new_tx_unit() rejects more.
    if (config.max_transfer_size > 65535) {
        FL_WARN("ParlioPeripheralMock: max_transfer_size too large: " << config.max_transfer_size);
        return false;
    }
    mConfig = config;
    mInitialized = true;
    mPinsTaken = false;
    return true;
}

bool ParlioPeripheralMockImpl::deinitialize() FL_NO_EXCEPT {
    // Settle engine state before tearing the peripheral down. The engine's
    // own initialize() re-init path (parlio_engine.cpp.hpp:1411) hits
    // deinitialize() between transmissions without first calling poll(), so
    // this is the natural place to clear any leftover async state. See
    // waitAllDone() for the full rationale.
    settleEngineState();
    mInitialized = false;
    mEnabled = false;
    return true;
}

bool ParlioPeripheralMockImpl::enable() FL_NO_EXCEPT {
    if (!mInitialized) {
        FL_WARN("ParlioPeripheralMock: Cannot enable - not initialized");
        return false;
    }
    mRefillCallback = nullptr;
    mRefillRequested = false;
    mQueueRanDry = false;
    mEnabled = true;
    return true;
}

bool ParlioPeripheralMockImpl::disable() FL_NO_EXCEPT {
    if (!mInitialized) {
        FL_WARN("ParlioPeripheralMock: Cannot disable - not initialized");
        return false;
    }
    mEnabled = false;
    return true;
}

//=============================================================================
// Transmission Methods
//=============================================================================

bool ParlioPeripheralMockImpl::transmit(const u8* buffer, size_t bit_count, u16 idle_value) FL_NO_EXCEPT {
    if (!mInitialized) {
        FL_WARN("ParlioPeripheralMock: Cannot transmit - not initialized");
        return false;
    }

    if (!mEnabled) {
        FL_WARN("ParlioPeripheralMock: Cannot transmit - not enabled");
        return false;
    }

    if (mShouldFailTransmit) {
        return false;
    }

    size_t byte_count = (bit_count + 7) / 8;

    // ESP-IDF refuses a transfer larger than the unit was created for.
    if (byte_count > mConfig.max_transfer_size) {
        return false;
    }

    const bool ends_now = mEndsInTransmit > 0 && --mEndsInTransmit == 0;
    if (ends_now && !mEndsItself) {
        while (!mHeldTransfers.empty()) {
            completeTransfer();
        }
        mSimulatedTimeUs += mEndsUs;
    }

    // Capture transmission data
    TransmissionRecord record;
    record.buffer_copy.resize(byte_count);
    if (record.buffer_copy.size() != byte_count) return false;
    fl::memcpy(record.buffer_copy.data(), buffer, byte_count);
    record.bit_count = bit_count;
    record.idle_value = idle_value;
    record.timestamp_us = mSimulatedTimeUs;
    record.config = mConfig;

    // Untranspose to extract per-pin waveforms
    fl::vector<fl::vector<u8>> per_pin_waveforms = untransposeParlioBitstreamInternal(
        buffer, bit_count, mConfig.data_width, mConfig.packing);

    mPerPinData.clear();
    if (per_pin_waveforms.size() < static_cast<size_t>(mConfig.data_width)) {
        return false; // out of memory
    }
    for (size_t i = 0; i < per_pin_waveforms.size() && i < static_cast<size_t>(mConfig.data_width); i++) {
        int gpio_pin = mConfig.gpio_pins[i];
        if (!mPerPinData.try_set(gpio_pin, fl::move(per_pin_waveforms[i]))) {
            mPerPinData.clear();
            return false;
        }
    }

    const auto previousSize = mHistory.size();
    mHistory.push_back(fl::move(record));
    if (mHistory.size() == previousSize) {
        mPerPinData.clear();
        return false;
    }
    mTransmitCount++;
    mTransmitting = true;
    mPendingTransmissions++;

    // A refilled frame cannot complete inside transmit(): the refill task has
    // to get its turn between two transfers.
    if (mHoldTransfers || mRefillCallback != nullptr) {
        if (mQueueRanDry) {
            mQueueRanDry = false;
            ++mStarvedCount;
        }
        mHeldTransfers.push_back({buffer, mHistory.size() - 1});
        while (ends_now && mEndsItself && !mHeldTransfers.empty()) {
            completeTransfer();
        }
        return true;
    }

    // Queue a deferred callback instead of firing recursively
    mDeferredCallbackCount++;

    // If we're not already inside a callback chain, pump now
    pumpDeferredCallbacks();

    return true;
}

bool ParlioPeripheralMockImpl::waitAllDone(u32 timeout_ms) FL_NO_EXCEPT {
    if (mShouldFailWait) {
        return false;
    }
    if (!mInitialized) {
        FL_WARN("ParlioPeripheralMock: Cannot wait - not initialized");
        return false;
    }
    // GAP CLOSURE (#2992 follow-up):
    //
    // Real ESP-IDF parlio_tx_unit_wait_all_done() blocks until the DMA queue
    // drains and the per-buffer txDone ISRs fire. After #2992 the engine
    // moved mTransmitting clearing out of the txDone ISR and into poll() —
    // so on real hardware too, returning from waitAllDone() does NOT by
    // itself clear mTransmitting; a poll() tick is also required.
    //
    // The mock has always fired txDone callbacks synchronously inside
    // transmit(), so by the time we get here every callback has run and
    // mStreamComplete is set. The only piece missing is the poll() tick.
    // Drive it here so consecutive beginTransmission() calls don't observe
    // a stuck mTransmitting=true from the previous frame.
    // Waiting takes time, in which queued transfers end.
    while (timeout_ms > 0 && !mHeldTransfers.empty()) {
        completeTransfer();
    }
    settleEngineState();
    mTransmitting = false;
    return mPendingTransmissions == 0;
}

void ParlioPeripheralMockImpl::settleEngineState() FL_NO_EXCEPT {
    // Single-threaded re-entrancy guard: ParlioEngine::poll() calls
    // waitAllDone(0), which would call us again.
    if (mSettlingEngine) {
        return;
    }
    mSettlingEngine = true;
    // One poll() tick is sufficient when mStreamComplete is already set
    // (the common path here); when nothing is pending it's a cheap no-op.
    ParlioEngine::getInstance().poll();
    mSettlingEngine = false;
}

//=============================================================================
// ISR Callback
//=============================================================================

bool ParlioPeripheralMockImpl::registerTxDoneCallback(void* callback, void* user_ctx) FL_NO_EXCEPT {
    if (mShouldFailRegisterCallback) {
        return false;
    }
    if (!mInitialized) {
        FL_WARN("ParlioPeripheralMock: Cannot register callback - not initialized");
        return false;
    }
    mCallback = callback;
    mUserCtx = user_ctx;
    return true;
}

bool ParlioPeripheralMockImpl::setRefillCallback(void (*callback)(void*), void* user_ctx) FL_NO_EXCEPT {
    mRefillSeen = true;
    mRefillCallback = callback;
    mRefillCtx = user_ctx;
    return true;
}

void ParlioPeripheralMockImpl::requestRefill() FL_NO_EXCEPT {
    mRefillRequested = true;
}

void ParlioPeripheralMockImpl::fireCallback() FL_NO_EXCEPT {
    if (mPendingTransmissions > 0) {
        mPendingTransmissions--;
    }
    if (mPendingTransmissions == 0) {
        mTransmitting = false;
    }

    if (mCallback != nullptr) {
        using CallbackType = bool (*)(void*, const void*, void*);
        auto callback_fn = reinterpret_cast<CallbackType>(mCallback); // ok reinterpret cast
        callback_fn(nullptr, nullptr, mUserCtx);
    }
}

void ParlioPeripheralMockImpl::completeTransfer() FL_NO_EXCEPT {
    if (!mHeldTransfers.empty()) {
        // The caller may reuse the buffer from the callback on: read it first.
        const HeldTransfer held = mHeldTransfers[0];
        mHeldTransfers.erase(mHeldTransfers.begin());
        if (held.history_index < mHistory.size()) {
            auto& copy = mHistory[held.history_index].buffer_copy;
            fl::memcpy(copy.data(), held.buffer, copy.size());
        }
        mQueueRanDry = mHeldTransfers.empty();
    }
    fireCallback();
}

void ParlioPeripheralMockImpl::pumpDeferredCallbacks() FL_NO_EXCEPT {
    // Re-entrancy guard: if we're already firing callbacks (from within
    // a callback that called transmit()), just let the outer loop handle it.
    if (mFiringCallbacks) {
        return;
    }
    mFiringCallbacks = true;

    // Process all deferred callbacks. Each callback may trigger more
    // transmit() calls which queue more callbacks, so loop until empty.
    while (mDeferredCallbackCount > 0) {
        mDeferredCallbackCount--;
        fireCallback();
    }

    mFiringCallbacks = false;
}

//=============================================================================
// DMA Memory Management
//=============================================================================

u8* ParlioPeripheralMockImpl::allocateDmaBuffer(size_t size) FL_NO_EXCEPT {
    size_t aligned_size = ((size + 63) / 64) * 64;
    if (mDmaAllocationLimit != 0 && aligned_size > mDmaAllocationLimit) {
        return nullptr;
    }
    void* buffer = nullptr;

#ifdef FL_IS_WIN
    buffer = _aligned_malloc(aligned_size, 64);
#else
    buffer = aligned_alloc(64, aligned_size);
#endif

    if (buffer == nullptr) {
        FL_WARN("ParlioPeripheralMock: Failed to allocate buffer (" << aligned_size << " bytes)");
    } else {
        mActiveDmaAllocations++;
        mBuffersBeforeRefill += mRefillSeen ? 0 : 1;
    }
    return static_cast<u8*>(buffer);
}

void ParlioPeripheralMockImpl::freeDmaBuffer(u8* buffer) FL_NO_EXCEPT {
    if (buffer != nullptr) {
        if (mActiveDmaAllocations > 0) {
            mActiveDmaAllocations--;
        }
#ifdef FL_IS_WIN
        _aligned_free(buffer);
#else
        fl::free(buffer);
#endif
    }
}

//=============================================================================
// Time and Delay — Simulated (instant, no real sleeping)
//=============================================================================

void ParlioPeripheralMockImpl::delay(u32 ms) FL_NO_EXCEPT {
    mSimulatedTimeUs += static_cast<u64>(ms) * 1000;
    if (!mHeldTransfers.empty()) {
        completeTransfer();
    }
    if (mRefillRequested && (!mRefillStall || mQueueRanDry) && mRefillCallback != nullptr) {
        mRefillRequested = false;
        mRefillCallback(mRefillCtx);
    }
}

void ParlioPeripheralMockImpl::delayMicroseconds(u32 us) FL_NO_EXCEPT {
    mSimulatedTimeUs += us;
}

u32 ParlioPeripheralMockImpl::millis() FL_NO_EXCEPT {
    return static_cast<u32>(mSimulatedTimeUs / 1000);
}

u64 ParlioPeripheralMockImpl::getMicroseconds() FL_NO_EXCEPT {
    return mSimulatedTimeUs;
}

void ParlioPeripheralMockImpl::freeDmaBuffer(void* ptr) FL_NO_EXCEPT {
    freeDmaBuffer(static_cast<u8*>(ptr));
}

//=============================================================================
// Mock-Specific API
//=============================================================================

void ParlioPeripheralMockImpl::setTransmitDelay(u32 microseconds) FL_NO_EXCEPT {
    mTransmitDelayUs = microseconds;
}

void ParlioPeripheralMockImpl::simulateTransmitComplete() FL_NO_EXCEPT {
    completeTransfer();
}

void ParlioPeripheralMockImpl::setTransmitFailure(bool should_fail) FL_NO_EXCEPT {
    mShouldFailTransmit = should_fail;
}

void ParlioPeripheralMockImpl::setWaitFailure(bool should_fail) FL_NO_EXCEPT {
    mShouldFailWait = should_fail;
}

void ParlioPeripheralMockImpl::setInitializeFailure(bool should_fail) FL_NO_EXCEPT {
    mShouldFailInitialize = should_fail;
}

void ParlioPeripheralMockImpl::setRegisterCallbackFailure(bool should_fail) FL_NO_EXCEPT {
    mShouldFailRegisterCallback = should_fail;
}

void ParlioPeripheralMockImpl::setDmaAllocationLimit(size_t max_bytes) FL_NO_EXCEPT {
    mDmaAllocationLimit = max_bytes;
}

void ParlioPeripheralMockImpl::setHoldTransfers(bool hold) FL_NO_EXCEPT {
    mHoldTransfers = hold;
}

void ParlioPeripheralMockImpl::setRefillStall(bool stall) FL_NO_EXCEPT {
    mRefillStall = stall;
}

void ParlioPeripheralMockImpl::setQueueEndsInTransmit(int n, u32 us, bool itself) FL_NO_EXCEPT {
    mEndsInTransmit = n;
    mEndsUs = us;
    mEndsItself = itself;
}

size_t ParlioPeripheralMockImpl::getStarvedCount() const FL_NO_EXCEPT {
    return mStarvedCount;
}

size_t ParlioPeripheralMockImpl::getActiveDmaAllocationCount() const FL_NO_EXCEPT {
    return mActiveDmaAllocations;
}

const fl::vector<ParlioPeripheralMock::TransmissionRecord>&
ParlioPeripheralMockImpl::getTransmissionHistory() const FL_NO_EXCEPT {
    return mHistory;
}

bool ParlioPeripheralMockImpl::isInitialized() const FL_NO_EXCEPT {
    return mInitialized;
}

bool ParlioPeripheralMockImpl::isEnabled() const FL_NO_EXCEPT {
    return mEnabled;
}

bool ParlioPeripheralMockImpl::isTransmitting() const FL_NO_EXCEPT {
    return mTransmitting;
}

size_t ParlioPeripheralMockImpl::getTransmitCount() const FL_NO_EXCEPT {
    return mTransmitCount;
}

const ParlioPeripheralConfig& ParlioPeripheralMockImpl::getConfig() const FL_NO_EXCEPT {
    return mConfig;
}

void ParlioPeripheralMockImpl::clearTransmissionHistory() FL_NO_EXCEPT {
    mHistory.clear();
    mPerPinData.clear();
    mPendingTransmissions = mHeldTransfers.size(); // these are still being sent
    mTransmitting = !mHeldTransfers.empty();
    for (auto& held : mHeldTransfers) {
        held.history_index = static_cast<size_t>(-1); // its record is gone
    }
}

fl::span<const u8> ParlioPeripheralMockImpl::getTransmissionDataForPin(int gpio_pin) const FL_NO_EXCEPT {
    if (mPerPinData.empty()) {
        return fl::span<const u8>();
    }
    auto it = mPerPinData.find(gpio_pin);
    if (it == mPerPinData.end()) {
        FL_WARN("ParlioPeripheralMock: GPIO pin " << gpio_pin << " not found in transmission data");
        return fl::span<const u8>();
    }
    return fl::span<const u8>(it->second);
}

void ParlioPeripheralMockImpl::reset() FL_NO_EXCEPT {
    mRefillSeen = false;
    mBuffersBeforeRefill = 0;
    mInitialized = false;
    mEnabled = false;
    mTransmitting = false;
    mTransmitCount = 0;

    fl::vector<int> empty_pins;
    mConfig = ParlioPeripheralConfig(empty_pins, 0, 0, 0, ParlioBitPackOrder::FL_PARLIO_MSB);

    mCallback = nullptr;
    mUserCtx = nullptr;
    mTransmitDelayUs = 0;
    mShouldFailTransmit = false;
    mShouldFailWait = false;
    mShouldFailInitialize = false;
    mShouldFailRegisterCallback = false;
    mDmaAllocationLimit = 0;
    mHoldTransfers = false;
    mHeldTransfers.clear();
    mRefillCallback = nullptr;
    mRefillCtx = nullptr;
    mRefillRequested = false;
    mRefillStall = false;
    mEndsInTransmit = 0;
    mPinsTaken = false;
    mQueueRanDry = false;
    mStarvedCount = 0;
    mHistory.clear();
    mPerPinData.clear();
    mPendingTransmissions = 0;
    mSimulatedTimeUs = 0;
    mDeferredCallbackCount = 0;
    mFiringCallbacks = false;
    mSettlingEngine = false;
}

//=============================================================================
// Public Untranspose Function
//=============================================================================

fl::vector<fl::pair<int, fl::vector<u8>>> ParlioPeripheralMock::untransposeParlioBitstream(
    fl::span<const u8> transposed_data,
    fl::span<const int> pins,
    ParlioBitPackOrder packing) FL_NO_EXCEPT {

    fl::vector<fl::pair<int, fl::vector<u8>>> result;

    if (transposed_data.empty() || pins.empty()) {
        return result;
    }

    size_t num_pins = pins.size();
    size_t bit_count = transposed_data.size() * 8;

    fl::vector<fl::vector<u8>> per_pin_waveforms = untransposeParlioBitstreamInternal(
        transposed_data.data(), bit_count, num_pins, packing);

    for (size_t i = 0; i < per_pin_waveforms.size() && i < pins.size(); i++) {
        int gpio_pin = pins[i];
        fl::pair<int, fl::vector<u8>> pair;
        pair.first = gpio_pin;
        pair.second = fl::move(per_pin_waveforms[i]);
        result.emplace_back(pair);
    }

    return result;
}

//=============================================================================
// Global Cleanup Function
//=============================================================================

void cleanup_parlio_mock() FL_NO_EXCEPT {
    ParlioEngine::getInstance().cleanup();
    auto& mock = ParlioPeripheralMock::instance();
    mock.clearTransmissionHistory();
}

} // namespace detail
} // namespace fl


#endif // FASTLED_STUB_IMPL || (!ARDUINO && (linux/apple/win32))
