#pragma once

// IWYU pragma: private

#include "fl/stl/atomic.h"
#include "fl/stl/cstddef.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace detail {

/// Default per-chunk no-progress timeout (ms) for ESP32 USB-Serial-JTAG and
/// TinyUSB CDC writes. At 12 Mbps USB FS, 20 ms drains >1 KB when a host is
/// reading while bounding worst-case stall before fast-drop engages.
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

/// Bounded, self-healing chunked USB TX loop.
///
/// Contract for `writeChunk(const u8* src, size_t chunkLen, u32 waitMs)`:
///   - Must block at most `waitMs` waiting for TX space (0 = non-blocking).
///   - Returns >0 (bytes accepted), 0 (timeout / FIFO full), or <0 (driver error).
///
/// Behavior:
///   - If `!isConnected()`: clears `state` stalled flag and returns 0 immediately.
///   - If `state.isStalled()`: probes with `waitMs = 0` so headless loops pay 0 ms;
///     clears stalled automatically as soon as any bytes are accepted.
///   - Otherwise waits up to `state.timeoutMs()` per chunk; on `0` return,
///     latches stalled iff still connected and stops immediately (never spins).
template <typename IsConnectedFn, typename WriteChunkFn>
inline size_t writeUsbBounded(UsbTxState& state,
                              fl::span<const u8> data,
                              size_t maxChunk,
                              IsConnectedFn&& isConnected,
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
        const size_t chunk = remaining < chunkLimit ? remaining : chunkLimit;
        const u32 waitMs = state.isStalled() ? 0u : state.timeoutMs();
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
