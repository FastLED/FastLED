// IWYU pragma: private

/// @file platforms/arm/nrf52/rx_device_nrf52.cpp.hpp
/// @brief Hardware SPIM EasyDMA oversampling RX capture for nRF52 (#5916).

#include "platforms/arm/nrf52/is_nrf52.h"

#if defined(FL_IS_NRF52)

#include "platforms/arm/nrf52/rx_device_nrf52.h"
#include "platforms/arm/nrf52/pin_map_nrf52.h"
#include "fl/channels/rx/decode_ws2812.h"
#include "fl/log/log.h"
#include "fl/stl/cstring.h"
#include "fl/stl/chrono.h"
#include "fl/system/yield.h"

FL_EXTERN_C_BEGIN
#include <nrf.h>         // IWYU pragma: keep
#include <nrf_gpio.h>    // IWYU pragma: keep
#include <nrf_spim.h>    // IWYU pragma: keep
FL_EXTERN_C_END

namespace fl {

namespace {

// Dedicated RX capture resources on nRF52:
// - SPIM3 on nRF52840/52833 (dedicated high-speed SPIM with 16-bit RXD.MAXCNT
//   up to 65,535 bytes); SPIM2 fallback on nRF52832 (8-bit RXD.MAXCNT max 255).
// - Started immediately in begin() rather than GPIOTE->PPI triggered so there
//   is zero hardware trigger blind spot on the very first rising edge (PPI->SPIM
//   startup measured ~500 ns on silicon, which clipped WS2812 bit 0).
constexpr u32 kRxSampleRateHz = 8000000u;      // 8 MHz -> 125 ns/bit, 1 byte/us
constexpr u32 kRxNsPerBit = 125u;
constexpr size_t kRxDefaultDmaBytes = 6144u;   // 6.144 ms (lead-in + frame + reset)
constexpr size_t kRxMaxDmaBytes = 40960u;      // 40.960 ms @ 8 MHz (covers 32 ms GPIO baseline + full-bandwidth LED frames)

#if defined(NRF_SPIM3)
constexpr size_t kRxHwMaxCnt = 65535u;
#else
constexpr size_t kRxHwMaxCnt = 255u;
#endif

inline NRF_SPIM_Type* nrf52RxSpim() FL_NO_EXCEPT {
#if defined(NRF_SPIM3)
    return NRF_SPIM3;
#else
    return NRF_SPIM2;
#endif
}

}  // namespace

Nrf52SpimRxDevice* Nrf52SpimRxDevice::sActiveOwner = nullptr;
bool Nrf52SpimRxDevice::sSpim3OwnedByTx = false;

fl::shared_ptr<RxDevice> Nrf52SpimRxDevice::create(int pin) FL_NO_EXCEPT {
    return fl::make_shared<Nrf52SpimRxDevice>(pin);
}

bool Nrf52SpimRxDevice::isSpim3Active() FL_NO_EXCEPT {
#if defined(NRF_SPIM3)
    return sActiveOwner != nullptr;
#else
    return false;
#endif
}

bool Nrf52SpimRxDevice::tryAcquireSpim3ForTx() FL_NO_EXCEPT {
#if defined(NRF_SPIM3)
    if (sActiveOwner != nullptr) {
        return false;
    }
    sSpim3OwnedByTx = true;
    return true;
#else
    return false;
#endif
}

void Nrf52SpimRxDevice::releaseSpim3ForTx() FL_NO_EXCEPT {
#if defined(NRF_SPIM3)
    sSpim3OwnedByTx = false;
#endif
}

Nrf52SpimRxDevice::Nrf52SpimRxDevice(int pin) FL_NO_EXCEPT
    : mPin(pin)
    , mHwPin(0)
    , mPinValid(false)
    , mArmed(false)
    , mFinished(false)
    , mHitIdle(false)
    , mOverflow(false)
    , mStartLow(true)
    , mLastWaitResult(RxWaitResult::TIMEOUT)
    , mSignalRangeMinNs(100)
    , mSignalRangeMaxNs(100000)
    , mSkipSignals(0)
    , mLastBeginError("") {
    mPinValid = platforms::nrf52ResolvePin(pin, mHwPin);
}

Nrf52SpimRxDevice::~Nrf52SpimRxDevice() FL_NO_EXCEPT {
    stopHardware();
}

const char* Nrf52SpimRxDevice::lastBeginError() const FL_NO_EXCEPT {
    return mLastBeginError;
}

void Nrf52SpimRxDevice::stopHardware() FL_NO_EXCEPT {
    // Only the owning instance may stop and release the shared SPIM peripheral.
    if (sActiveOwner != this) {
        return;
    }

    NRF_SPIM_Type* spim = nrf52RxSpim();
    if (spim->ENABLE != 0u) {
        spim->TASKS_STOP = 1u;
        const u32 t0 = fl::millis();
        while (spim->EVENTS_STOPPED == 0u &&
               static_cast<u32>(fl::millis() - t0) < 5u) {
        }
        nrf_spim_disable(spim);
    }
    spim->EVENTS_STARTED = 0u;
    spim->EVENTS_END = 0u;
    spim->EVENTS_STOPPED = 0u;
    sActiveOwner = nullptr;
}

bool Nrf52SpimRxDevice::begin(const RxConfig& config) FL_NO_EXCEPT {
#if defined(NRF_SPIM3)
    if (sSpim3OwnedByTx) {
        mLastBeginError = "nRF52 SPIM3 peripheral currently owned by 4-lane SPI TX";
        return false;
    }
#endif
    if (sActiveOwner != nullptr && sActiveOwner != this) {
        mLastBeginError = "nRF52 SPIM RX peripheral already owned by another active capture";
        return false;
    }

    stopHardware();
    mEdges.clear();
    mArmed = false;
    mFinished = false;
    mHitIdle = false;
    mOverflow = false;
    mLastWaitResult = RxWaitResult::TIMEOUT;
    mLastBeginError = "";

    if (!mPinValid) {
        mLastBeginError = "Invalid nRF52 RX pin";
        return false;
    }

    mStartLow = config.start_low;
    mSignalRangeMinNs = config.signal_range_min_ns;
    mSignalRangeMaxNs = (config.signal_range_max_ns > 0) ? config.signal_range_max_ns : 100000u;
    mSkipSignals = config.skip_signals;

    // Always capture at full 8 MHz (125 ns/bit, 1 byte/us) so narrow pulses
    // remain resolved regardless of signal_range_max_ns. Size the DMA window
    // to fit both high-speed LED frames and longer idle-threshold captures
    // (e.g. testRxChannel's 32 ms toggle train + 2 ms idle).
    size_t target_bytes = kRxDefaultDmaBytes;
    if (config.buffer_size > 0) {
        const size_t est = (config.buffer_size * 3u) / 4u + 2048u;
        if (est > target_bytes) {
            target_bytes = (est > kRxMaxDmaBytes) ? kRxMaxDmaBytes : est;
        }
    }
    if (mSignalRangeMaxNs >= 1000000u) {
        // Long idle thresholds (e.g. 2 ms GPIO baseline) require a wider window
        // at full 8 MHz bandwidth.
        if (target_bytes < kRxMaxDmaBytes) {
            target_bytes = kRxMaxDmaBytes;
        }
    }
    if (target_bytes > kRxHwMaxCnt) {
        mLastBeginError = "Requested nRF52 SPIM RX capture exceeds hardware RXD.MAXCNT limit";
        return false;
    }
    if (mDmaBuf.size() < target_bytes) {
        mDmaBuf.resize(target_bytes);
    }
    if (mDmaBuf.size() < target_bytes) {
        mLastBeginError = "Failed to allocate nRF52 RX EasyDMA buffer";
        return false;
    }
    fl::memset(mDmaBuf.data(), mStartLow ? 0x00 : 0xFF, target_bytes);

    // Configure RX pin as input (keep input buffer connected)
    nrf_gpio_cfg_input(mHwPin, NRF_GPIO_PIN_NOPULL);

    // Configure SPIM for MISO-only EasyDMA oversampling at 8 MHz (125 ns/bit).
    // PSEL.SCK and PSEL.MOSI are disconnected so only MISO is sampled.
    NRF_SPIM_Type* spim = nrf52RxSpim();
    nrf_spim_disable(spim);
    nrf_spim_pins_set(spim, NRF_SPIM_PIN_NOT_CONNECTED, NRF_SPIM_PIN_NOT_CONNECTED, mHwPin);
    nrf_spim_configure(spim, NRF_SPIM_MODE_0, NRF_SPIM_BIT_ORDER_MSB_FIRST);
    nrf_spim_frequency_set(spim, NRF_SPIM_FREQ_8M);
    spim->TXD.PTR = 0u;
    spim->TXD.MAXCNT = 0u;
    spim->RXD.PTR = reinterpret_cast<u32>(mDmaBuf.data());  // ok reinterpret cast
    spim->RXD.MAXCNT = static_cast<u32>(target_bytes);
    spim->SHORTS = 0u;
    spim->INTENCLR = 0xFFFFFFFFu;
    spim->EVENTS_STARTED = 0u;
    spim->EVENTS_END = 0u;
    spim->EVENTS_STOPPED = 0u;
    nrf_spim_enable(spim);

    sActiveOwner = this;
    // Start sampling immediately so SPIM is already clocking when TX begins.
    spim->TASKS_START = 1u;
    mArmed = true;
    return true;
}

bool Nrf52SpimRxDevice::finished() const FL_NO_EXCEPT {
    if (mFinished) {
        return true;
    }
    if (!mArmed || sActiveOwner != this) {
        return false;
    }
    NRF_SPIM_Type* spim = nrf52RxSpim();
    return spim->EVENTS_END != 0u;
}

void Nrf52SpimRxDevice::extractEdgesFromDma() FL_NO_EXCEPT {
    mEdges.clear();
    mHitIdle = false;
    mOverflow = false;
    NRF_SPIM_Type* spim = nrf52RxSpim();
    size_t captured_bytes = spim->RXD.AMOUNT;
    if (captured_bytes == 0 || captured_bytes > mDmaBuf.size()) {
        captured_bytes = mDmaBuf.size();
    }

    const u8* data = mDmaBuf.data();
    const bool idle_high = !mStartLow;
    const u8 idle_byte = idle_high ? 0xFFu : 0x00u;
    const u32 idle_stop_bits = (mSignalRangeMaxNs + kRxNsPerBit - 1u) / kRxNsPerBit;

    bool have_active = false;
    bool cur_level = !idle_high;
    u32 run_bits = 0;
    u32 skipped = 0;

    auto emit_run = [&](bool level, u32 bits) {
        if (mOverflow) {
            return;
        }
        const u32 ns = bits * kRxNsPerBit;
        if (ns < mSignalRangeMinNs) {
            return;
        }
        if (skipped < mSkipSignals) {
            skipped++;
            return;
        }
        const size_t before = mEdges.size();
        mEdges.push_back(EdgeTime(level, ns));
        if (mEdges.size() == before) {
            mOverflow = true;
        }
    };

    for (size_t byte_idx = 0; byte_idx < captured_bytes && !mHitIdle; ++byte_idx) {
        const u8 b = data[byte_idx];
        // Fast skip of leading idle bytes before the first active edge
        if (!have_active && b == idle_byte) {
            continue;
        }
        // Fast path for all-0x00 or all-0xFF bytes (8 identical bits = 1 us)
        if (have_active && ((b == 0x00 && !cur_level) || (b == 0xFF && cur_level))) {
            run_bits += 8u;
            if (cur_level == idle_high && run_bits >= idle_stop_bits) {
                // Honor signal_range_max_ns strictly: end capture on idle
                // without emitting the terminating idle run, leaving the last
                // active HIGH pulse unclosed (matching RMT/PIO RX so
                // decodeWs2812Edges decodes the final bit for any reset_min_us).
                mHitIdle = true;
            }
            continue;
        }
        for (int bit = 7; bit >= 0; --bit) {
            const bool level = ((b >> bit) & 1u) != 0u;
            if (!have_active) {
                if (level == idle_high) {
                    continue;  // skip any pre-edge idle bits
                }
                have_active = true;
                cur_level = level;
                run_bits = 1u;
                continue;
            }
            if (level == cur_level) {
                run_bits++;
                if (cur_level == idle_high && run_bits >= idle_stop_bits) {
                    mHitIdle = true;
                    break;
                }
            } else {
                emit_run(cur_level, run_bits);
                cur_level = level;
                run_bits = 1u;
            }
        }
    }

    if (have_active && !mHitIdle && run_bits > 0u) {
        emit_run(cur_level, run_bits);
    }
}

void Nrf52SpimRxDevice::finalizeIfEnded() FL_NO_EXCEPT {
    if (!mArmed || mFinished || sActiveOwner != this) {
        return;
    }
    NRF_SPIM_Type* spim = nrf52RxSpim();
    if (spim->EVENTS_END == 0u) {
        return;
    }
    extractEdgesFromDma();
    stopHardware();
    mArmed = false;
    mFinished = true;
    if (mOverflow) {
        mLastWaitResult = RxWaitResult::BUFFER_OVERFLOW;
    } else if (mEdges.empty()) {
        mLastWaitResult = RxWaitResult::TIMEOUT;
    } else if (!mHitIdle) {
        mLastWaitResult = RxWaitResult::BUFFER_OVERFLOW;
    } else {
        mLastWaitResult = RxWaitResult::SUCCESS;
    }
}

RxWaitResult Nrf52SpimRxDevice::wait(u32 timeout_ms) FL_NO_EXCEPT {
    if (mFinished) {
        return mLastWaitResult;
    }
    if (!mArmed || sActiveOwner != this) {
        return RxWaitResult::TIMEOUT;
    }

    NRF_SPIM_Type* spim = nrf52RxSpim();
    const u32 start_ms = fl::millis();

    for (;;) {
        // Wait for current EasyDMA window to finish while honoring timeout_ms
        while (spim->EVENTS_END == 0u) {
            if (static_cast<u32>(fl::millis() - start_ms) >= timeout_ms) {
                stopHardware();
                mArmed = false;
                mFinished = true;
                mLastWaitResult = RxWaitResult::TIMEOUT;
                return mLastWaitResult;
            }
            fl::yield();
        }

        extractEdgesFromDma();
        if (mOverflow || !mEdges.empty()) {
            stopHardware();
            mArmed = false;
            mFinished = true;
            mLastWaitResult = (!mOverflow && mHitIdle)
                                  ? RxWaitResult::SUCCESS
                                  : RxWaitResult::BUFFER_OVERFLOW;
            return mLastWaitResult;
        }

        if (static_cast<u32>(fl::millis() - start_ms) >= timeout_ms) {
            stopHardware();
            mArmed = false;
            mFinished = true;
            mLastWaitResult = RxWaitResult::TIMEOUT;
            return mLastWaitResult;
        }

        // No active edges yet; re-arm next EasyDMA window within timeout_ms
        spim->EVENTS_STARTED = 0u;
        spim->EVENTS_END = 0u;
        spim->EVENTS_STOPPED = 0u;
        spim->TASKS_START = 1u;
    }
}

fl::result<u32, DecodeError> Nrf52SpimRxDevice::decode(
    const ChipsetTiming4Phase& timing, fl::span<u8> out) FL_NO_EXCEPT {
    finalizeIfEnded();
    fl::span<const EdgeTime> edges(mEdges.data(), mEdges.size());
    return channels::rx::decodeWs2812Edges(timing, edges, out);
}

size_t Nrf52SpimRxDevice::getRawEdgeTimes(fl::span<EdgeTime> out, size_t offset) FL_NO_EXCEPT {
    finalizeIfEnded();
    if (offset >= mEdges.size() || out.empty()) {
        return 0;
    }
    const size_t avail = mEdges.size() - offset;
    const size_t count = (avail < out.size()) ? avail : out.size();
    for (size_t i = 0; i < count; ++i) {
        out[i] = mEdges[offset + i];
    }
    return count;
}

const char* Nrf52SpimRxDevice::name() const FL_NO_EXCEPT {
    return "NRF52_SPIM_RX";
}

int Nrf52SpimRxDevice::getPin() const FL_NO_EXCEPT {
    return mPin;
}

bool Nrf52SpimRxDevice::injectEdges(fl::span<const EdgeTime> edges) FL_NO_EXCEPT {
    stopHardware();
    mEdges.clear();
    mEdges.reserve(edges.size());
    for (size_t i = 0; i < edges.size(); ++i) {
        mEdges.push_back(edges[i]);
    }
    mArmed = false;
    mFinished = true;
    mHitIdle = true;
    mLastWaitResult = RxWaitResult::SUCCESS;
    return true;
}

}  // namespace fl

#endif  // FL_IS_NRF52
