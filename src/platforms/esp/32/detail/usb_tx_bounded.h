#pragma once

// IWYU pragma: private

#include "fl/stl/atomic.h"
#include "fl/stl/cstddef.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace detail {

/// Default total operation timeout (ms) for ESP32 USB-Serial-JTAG and TinyUSB
/// CDC writes. At 12 Mbps USB FS plus the 4 KB TX ring, 20 ms drains multi-KB
/// frames when a host is reading while strictly bounding worst-case stall.
constexpr u32 kDefaultUsbTxTimeoutMs = 20;

/// Thread-safe TX stall-tracking state shared by ESP32 USB console backends.
struct UsbTxState {
    fl::atomic<u32> mTimeoutMs;
    fl::atomic<bool> mStalled;

    explicit UsbTxState(u32 initialTimeoutMs = kDefaultUsbTxTimeoutMs,
                        bool initialStalled = false) FL_NO_EXCEPT
        : mTimeoutMs(initialTimeoutMs), mStalled(initialStalled) {}

    UsbTxState(const UsbTxState& other) FL_NO_EXCEPT
        : mTimeoutMs(other.timeoutMs()), mStalled(other.isStalled()) {}

    UsbTxState& operator=(const UsbTxState& other) FL_NO_EXCEPT {
        if (this != &other) {
            mTimeoutMs.store(other.timeoutMs());
            mStalled.store(other.isStalled());
        }
        return *this;
    }

    u32 timeoutMs() const FL_NO_EXCEPT { return mTimeoutMs.load(); }
    void setTimeoutMs(u32 ms) FL_NO_EXCEPT { mTimeoutMs.store(ms); }
    bool isStalled() const FL_NO_EXCEPT { return mStalled.load(); }
    void setStalled(bool value) FL_NO_EXCEPT { mStalled.store(value); }
};

/// Bounded, self-healing chunked USB TX loop with a single operation deadline.
///
/// Contract for `writeChunk(const u8* src, size_t chunkLen, u32 waitMs)`:
///   - Must block at most `waitMs` waiting for TX space (0 = non-blocking).
///   - Returns >0 (bytes accepted), 0 (timeout / FIFO full), or <0 (driver error).
///
/// Contract for `nowMs()`:
///   - Monotonic millisecond clock (wrap-safe via unsigned subtraction).
///
/// Behavior:
///   - If `!isConnected()`: clears `state` stalled flag and returns 0 immediately.
///   - If `state.isStalled()`: probes with `waitMs = 0` so headless loops pay 0 ms;
///     clears stalled automatically as soon as any bytes are accepted.
///   - Tracks one overall deadline from `startMs` (`budgetMs` total across all
///     chunks, including any prior mutex wait accounted for by `startMs`).
///     When the deadline expires with remaining bytes or `writeChunk` returns 0,
///     latches stalled iff still connected and stops immediately.
template <typename IsConnectedFn, typename NowMsFn, typename WriteChunkFn>
inline size_t writeUsbBounded(UsbTxState& state,
                              fl::span<const u8> data,
                              size_t maxChunk,
                              u32 startMs,
                              u32 budgetMs,
                              IsConnectedFn&& isConnected,
                              NowMsFn&& nowMs,
                              WriteChunkFn&& writeChunk) FL_NO_EXCEPT {
    if (data.empty()) {
        return 0;
    }
    if (!isConnected()) {
        state.setStalled(false);
        return 0;
    }

    size_t totalWritten = 0;
    const u8* src = data.data();
    size_t remaining = data.size();
    const size_t chunkLimit = maxChunk > 0 ? maxChunk : remaining;

    while (remaining > 0) {
        if (!isConnected()) {
            state.setStalled(false);
            break;
        }

        u32 waitMs = 0;
        if (!state.isStalled()) {
            const u32 elapsed = nowMs() - startMs;
            if (elapsed >= budgetMs) {
                if (totalWritten > 0) {
                    // Overall deadline expired across slow partial chunks.
                    state.setStalled(isConnected());
                    break;
                }
                waitMs = 0;
            } else {
                waitMs = budgetMs - elapsed;
            }
        }

        const size_t chunk = remaining < chunkLimit ? remaining : chunkLimit;
        const i32 written = writeChunk(src, chunk, waitMs);
        if (written > 0) {
            state.setStalled(false);
            const size_t n = static_cast<size_t>(written);
            const size_t advance = n < chunk ? n : chunk;
            src += advance;
            remaining -= advance;
            totalWritten += advance;
        } else if (written == 0) {
            state.setStalled(isConnected());
            break;
        } else {
            break;
        }
    }

    return totalWritten;
}

}  // namespace detail
}  // namespace fl
