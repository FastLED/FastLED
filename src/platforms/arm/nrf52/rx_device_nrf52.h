#pragma once

// IWYU pragma: private

/// @file platforms/arm/nrf52/rx_device_nrf52.h
/// @brief Hardware oversampling RX capture device for Nordic nRF52 (#5916).
///
/// Uses SPIM EasyDMA MISO sampling at 8 MHz (125 ns/bit = 1 byte/us) for
/// zero-CPU, zero-ISR waveform capture on nRF52840/52833 (SPIM3) and
/// nRF52832 (SPIM2).

#include "platforms/arm/nrf52/is_nrf52.h"

#if defined(FL_IS_NRF52)

#include "fl/channels/rx.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/vector.h"

namespace fl {

class Nrf52SpimRxDevice : public RxDevice {
  public:
    static fl::shared_ptr<RxDevice> create(int pin) FL_NO_EXCEPT;

    /// Shared SPIM3 ownership coordination between RX capture and 4-lane SPI TX.
    static bool isSpim3Active() FL_NO_EXCEPT;
    static bool tryAcquireSpim3ForTx() FL_NO_EXCEPT;
    static void releaseSpim3ForTx() FL_NO_EXCEPT;

    bool begin(const RxConfig& config) FL_NO_EXCEPT override;
    const char* lastBeginError() const FL_NO_EXCEPT override;
    bool finished() const FL_NO_EXCEPT override;
    RxWaitResult wait(u32 timeout_ms) FL_NO_EXCEPT override;
    fl::result<u32, DecodeError> decode(const ChipsetTiming4Phase& timing,
                                        fl::span<u8> out) FL_NO_EXCEPT override;
    size_t getRawEdgeTimes(fl::span<EdgeTime> out, size_t offset = 0) FL_NO_EXCEPT override;
    const char* name() const FL_NO_EXCEPT override;
    int getPin() const FL_NO_EXCEPT override;
    bool injectEdges(fl::span<const EdgeTime> edges) FL_NO_EXCEPT override;
    ~Nrf52SpimRxDevice() FL_NO_EXCEPT override;

  private:
    template <typename T, typename... Args>
    friend fl::shared_ptr<T> fl::adl_barrier::make_shared(Args&&... args) FL_NO_EXCEPT;
    explicit Nrf52SpimRxDevice(int pin) FL_NO_EXCEPT;

    void stopHardware() FL_NO_EXCEPT;
    void extractEdgesFromDma() FL_NO_EXCEPT;
    void finalizeIfEnded() FL_NO_EXCEPT;

    int mPin;
    u32 mHwPin;
    bool mPinValid;
    bool mArmed;
    bool mFinished;
    bool mHitIdle;
    bool mOverflow;
    bool mStartLow;
    RxWaitResult mLastWaitResult;
    u32 mSignalRangeMinNs;
    u32 mSignalRangeMaxNs;
    u32 mSkipSignals;
    const char* mLastBeginError;
    fl::vector<u8> mDmaBuf;
    fl::vector<EdgeTime> mEdges;

    static Nrf52SpimRxDevice* sActiveOwner;
    static bool sSpim3OwnedByTx;
};

}  // namespace fl

#endif  // FL_IS_NRF52
