#pragma once

// IWYU pragma: private

#include "fl/stl/atomic.h"
#include "fl/stl/cstddef.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"

#ifndef FL_ESP32_USB_CDC_TX_TIMEOUT_MS
#define FL_ESP32_USB_CDC_TX_TIMEOUT_MS 20
#endif

namespace fl {
namespace detail {

/// Default total operation timeout (ms) for ESP32 USB-Serial-JTAG and TinyUSB
/// CDC writes. At 12 Mbps USB FS plus the 4 KB TX ring, 20 ms drains multi-KB
/// frames when a host is reading while strictly bounding worst-case stall.
constexpr u32 kDefaultUsbTxTimeoutMs = static_cast<u32>(FL_ESP32_USB_CDC_TX_TIMEOUT_MS);

/// Thread-safe TX stall-tracking state shared by ESP32 USB console backends.
///
/// Packs `stalled` (bit 0) and a monotonic write generation (bits 1..31) into
/// a single atomic word so `recordProgress()` and `latchStalledIfUnchanged()`
/// are race-free via CAS with zero TOCTOU window across concurrent tasks.
struct UsbTxState {
    static constexpr u32 kStalledBit = 1u;
    static constexpr u32 kGenStep = 2u;

    fl::atomic<u32> mTimeoutMs;
    fl::atomic<u32> mPackedState;  // bit 0 = stalled, bits 1..31 = generation

    explicit UsbTxState(u32 initialTimeoutMs = kDefaultUsbTxTimeoutMs,
                        bool initialStalled = false) FL_NO_EXCEPT
        : mTimeoutMs(initialTimeoutMs),
          mPackedState(initialStalled ? kStalledBit : 0u) {}

    UsbTxState(const UsbTxState& other) FL_NO_EXCEPT
        : mTimeoutMs(other.timeoutMs()),
          mPackedState(other.mPackedState.load()) {}

    UsbTxState& operator=(const UsbTxState& other) FL_NO_EXCEPT {
        if (this != &other) {
            mTimeoutMs.store(other.timeoutMs());
            mPackedState.store(other.mPackedState.load());
        }
        return *this;
    }

    u32 timeoutMs() const FL_NO_EXCEPT { return mTimeoutMs.load(); }
    void setTimeoutMs(u32 ms) FL_NO_EXCEPT { mTimeoutMs.store(ms); }
    bool isStalled() const FL_NO_EXCEPT { return (mPackedState.load() & kStalledBit) != 0u; }

    void setStalled(bool value) FL_NO_EXCEPT {
        u32 cur = mPackedState.load();
        for (;;) {
            const u32 next = value ? (cur | kStalledBit) : (cur & ~kStalledBit);
            if (mPackedState.compare_exchange_weak(cur, next)) {
                return;
            }
        }
    }

    /// Snapshot the current write generation (with stalled bit masked off).
    u32 writeGen() const FL_NO_EXCEPT { return mPackedState.load() & ~kStalledBit; }

    /// Atomically clear stalled and advance generation; returns new generation.
    u32 recordProgress() FL_NO_EXCEPT {
        u32 cur = mPackedState.load();
        for (;;) {
            const u32 nextGen = (cur & ~kStalledBit) + kGenStep;
            if (mPackedState.compare_exchange_weak(cur, nextGen)) {
                return nextGen;
            }
        }
    }

    /// Atomically latch stalled iff no concurrent write advanced generation
    /// past `expectedGen`.
    bool latchStalledIfUnchanged(u32 expectedGen) FL_NO_EXCEPT {
        u32 expected = expectedGen;
        if (mPackedState.compare_exchange_strong(expected, expectedGen | kStalledBit)) {
            return true;
        }
        // Already stalled at the same generation counts as latched.
        return expected == (expectedGen | kStalledBit);
    }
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
///   - If `budgetMs == 0`: continues non-blocking chunks (`waitMs = 0`) until
///     completion or a zero/error return without prematurely truncating multi-chunk
///     writes.
///   - If `budgetMs > 0`: tracks one overall deadline from `startMs` across all
///     chunks (including any prior mutex wait accounted for by `startMs`).
///     When the deadline expires with remaining bytes or `writeChunk` returns 0,
///     latches stalled via atomic CAS iff still connected and no concurrent
///     write succeeded.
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
    u32 observedGen = state.writeGen();

    while (remaining > 0) {
        if (!isConnected()) {
            state.setStalled(false);
            break;
        }

        u32 waitMs = 0;
        if (!state.isStalled() && budgetMs > 0) {
            const u32 elapsed = nowMs() - startMs;
            if (elapsed >= budgetMs) {
                if (totalWritten > 0) {
                    if (isConnected()) {
                        state.latchStalledIfUnchanged(observedGen);
                    } else {
                        state.setStalled(false);
                    }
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
            observedGen = state.recordProgress();
            const size_t n = static_cast<size_t>(written);
            const size_t advance = n < chunk ? n : chunk;
            src += advance;
            remaining -= advance;
            totalWritten += advance;
        } else if (written == 0) {
            if (isConnected()) {
                state.latchStalledIfUnchanged(observedGen);
            } else {
                state.setStalled(false);
            }
            break;
        } else {
            break;
        }
    }

    return totalWritten;
}

/// Clamp a requested USB flush timeout against the configured TX timeout
/// budget so default `fl::flush()` (1000 ms UART default) cannot bypass
/// the bounded USB-CDC / USB-Serial-JTAG stall ceiling (default 20 ms).
inline u32 clampUsbFlushTimeoutMs(const UsbTxState& state,
                                  u32 requestedTimeoutMs) FL_NO_EXCEPT {
    const u32 txTimeoutMs = state.timeoutMs();
    return requestedTimeoutMs < txTimeoutMs ? requestedTimeoutMs : txTimeoutMs;
}

}  // namespace detail
}  // namespace fl
