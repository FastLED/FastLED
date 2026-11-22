/// @file channel_driver.h
/// @brief Minimal interface for LED channel transmission drivers
///
/// This pure interface defines the contract for LED channel drivers without
/// imposing any specific state management or batching strategy. Concrete
/// implementations handle their own internal state as needed.
///
/// Design Philosophy:
/// - Pure interface: No state management, no helper methods
/// - Three operations: enqueue(), show(), poll()
/// - Flexible: Implementations decide when/how to batch and transmit
/// - Composable: Easy to delegate and wrap (e.g., ChannelManager)
///
/// Migration from ChannelEngine:
/// The old ChannelEngine base class managed shared state (mPendingChannels,
/// mTransmittingChannels, mLastError) which complicated delegation patterns.
/// This interface leaves all state management to concrete implementations.

#pragma once

#include "fl/channels/can_match.h"      // free fl::canMatch / canMatchBulk
#include "fl/channels/capabilities.h"   // DriverCapabilities, PinGroup, ChannelRequest, HandleResult
#include "fl/channels/worker_config.h"
#include "fl/stl/atomic.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/span.h"
#include "fl/stl/string.h"  // IWYU pragma: keep

namespace fl {

// Forward declarations
class ChannelData;
FASTLED_SHARED_PTR(ChannelData);

/// @brief Minimal interface for LED channel transmission drivers
///
/// Pure interface with no state management. Concrete implementations
/// handle their own batching, error tracking, and cleanup logic.
///
/// State Machine Behavior:
/// Typical flow: READY → BUSY → DRAINING → READY
///
/// Usage Pattern:
/// 1. Call enqueue() one or more times to submit LED data
/// 2. Call show() to trigger transmission
/// 3. Call poll() to check transmission status and perform cleanup
///
/// Implementation Guidelines:
/// - enqueue(): Store channel data for later transmission
/// - show(): Initiate transmission of enqueued data (may block if BUSY/DRAINING)
/// - poll(): Return current hardware state and perform cleanup when complete
class IChannelDriver {
public:
    /// @brief ISR-safe callback handle invoked when the manager should poll again.
    ///
    /// ChannelManager installs this callback on every driver and owns the
    /// corresponding wait primitive. A driver may call it from an ISR when a
    /// chunk, batch, or transfer changed state. It does not imply READY; it only
    /// means the manager should wake and poll. Drivers that do not have such a
    /// signal leave this unused; the manager's timed wait slice is the fallback.
    struct PollNeededCallback {
        using Callback = void (*)(void*);

        Callback callback = nullptr;
        void* context = nullptr;

        constexpr PollNeededCallback() FL_NO_EXCEPT = default;
        constexpr PollNeededCallback(Callback cb, void* ctx) FL_NO_EXCEPT
            : callback(cb), context(ctx) {}

        bool isValid() const FL_NO_EXCEPT { return callback != nullptr; }
        explicit operator bool() const FL_NO_EXCEPT { return isValid(); }

        void invoke() const FL_NO_EXCEPT {
            if (callback != nullptr) {
                callback(context);
            }
        }
    };

    /// @brief ISR-safe storage for a poll-needed callback handle.
    ///
    /// Task context installs or clears the handle. ISR context calls invoke().
    /// The callback/context pair is published as one immutable snapshot pointer
    /// so an ISR cannot observe a function from one registration and a context
    /// from another.
    class PollNeededCallbackSlot {
      private:
        struct Snapshot {
            explicit Snapshot(PollNeededCallback cb) FL_NO_EXCEPT
                : callback(cb), next(nullptr) {}

            PollNeededCallback callback;
            Snapshot* next;
        };

      public:
        PollNeededCallbackSlot() FL_NO_EXCEPT
            : mSnapshot(nullptr), mRetired(nullptr) {}

        ~PollNeededCallbackSlot() FL_NO_EXCEPT {
            Snapshot* active =
                mSnapshot.exchange(nullptr, fl::memory_order_acq_rel);
            destroySnapshots(active);
            destroySnapshots(mRetired);
            mRetired = nullptr;
        }

        void set(PollNeededCallback callback) FL_NO_EXCEPT {
            if (callback.callback == nullptr) {
                clear();
                return;
            }
            Snapshot* snapshot = new Snapshot(callback); // ok bare allocation
            retire(mSnapshot.exchange(snapshot, fl::memory_order_acq_rel));
        }

        void clear() FL_NO_EXCEPT {
            retire(mSnapshot.exchange(nullptr, fl::memory_order_acq_rel));
        }

        void invoke() const FL_NO_EXCEPT {
            Snapshot* snapshot = mSnapshot.load(fl::memory_order_acquire);
            if (snapshot == nullptr) {
                return;
            }
            snapshot->callback.invoke();
        }

      private:
        void retire(Snapshot* snapshot) FL_NO_EXCEPT {
            if (snapshot == nullptr) {
                return;
            }
            // An ISR may already have loaded this pointer, so reclaim only when
            // the slot is destroyed and driver teardown has quiesced callbacks.
            snapshot->next = mRetired;
            mRetired = snapshot;
        }

        static void destroySnapshots(Snapshot* snapshot) FL_NO_EXCEPT {
            while (snapshot != nullptr) {
                Snapshot* next = snapshot->next;
                delete snapshot; // ok bare allocation
                snapshot = next;
            }
        }

        fl::atomic<Snapshot*> mSnapshot;
        Snapshot* mRetired;
    };

    /// @brief Driver capabilities
    struct Capabilities {
        bool supportsClockless;  ///< Supports clockless protocols (WS2812, SK6812, etc.)
        bool supportsSpi;        ///< Supports SPI protocols (APA102, SK9822, etc.)

        /// @brief Default constructor (no capabilities)
        constexpr Capabilities() FL_NO_EXCEPT : supportsClockless(false), supportsSpi(false) {}

        /// @brief Constructor with explicit capabilities
        constexpr Capabilities(bool clockless, bool spi) FL_NO_EXCEPT
            : supportsClockless(clockless), supportsSpi(spi) {}
    };

    /// @brief Driver state returned by poll()
    /// @note Backward compatible: DriverState::READY, BUSY, DRAINING, ERROR still work
    /// @note A plain value on purpose (#5380): poll() runs several times per
    ///       show(), so the result carries no string. When the state is ERROR,
    ///       read the text from IChannelDriver::errorMessage().
    struct DriverState {
        enum Value {
            READY,      ///< Hardware idle; ready to accept new transmissions
            BUSY,       ///< Active: channels transmitting or queued
            DRAINING,   ///< All channels submitted; still transmitting
            ERROR,      ///< Driver encountered an error (see errorMessage())
        };

        Value state;        ///< Current driver state

        /// @brief Construct from state
        constexpr DriverState(Value v) FL_NO_EXCEPT : state(v) {}

        /// @brief Implicit conversion to Value for backward compatibility
        constexpr operator Value() const FL_NO_EXCEPT { return state; }

        /// @brief Comparison operators for backward compatibility
        constexpr bool operator==(Value v) const FL_NO_EXCEPT { return state == v; }
        constexpr bool operator!=(Value v) const FL_NO_EXCEPT { return state != v; }
    };

    /// @brief Enqueue channel data for transmission
    /// @param channelData Channel data to transmit
    /// @note Behavior depends on implementation - may batch or transmit immediately
    /// @note Non-blocking. Data is stored until show() is called (typical pattern).
    /// @note Clever implementations may begin transmission early to save memory.
    virtual void enqueue(ChannelDataPtr channelData) FL_NO_EXCEPT = 0;

    /// @brief Trigger transmission of enqueued data
    /// @note May block depending on current driver state (poll() returns BUSY/DRAINING)
    /// @note Typical behavior: Wait for hardware to be READY, then transmit all enqueued data
    virtual void show() FL_NO_EXCEPT = 0;

    /// @brief Query driver state and perform maintenance
    /// @return Current DriverState (a plain enum value; no string is built)
    /// @note Non-blocking. Returns immediately with current hardware status.
    /// @note Implementations should use this to:
    ///   - Check hardware transmission status
    ///   - Clear channel "in use" flags when transmission completes
    ///   - Return ERROR and expose the reason through errorMessage()
    virtual DriverState poll() FL_NO_EXCEPT = 0;

    /// @brief Text describing the error behind the last poll() that returned ERROR
    /// @return NUL-terminated message, or "" when the driver has none.
    /// @note Read only after poll() returned ERROR; it is off the poll hot
    ///       path (#5380). The pointer stays valid until the next non-const
    ///       call on the driver.
    virtual const char* errorMessage() const FL_NO_EXCEPT { return ""; }

    /// @brief Get the driver name for affinity binding
    /// @return Driver name (e.g., "RMT", "SPI", "PARLIO"), or empty string if unnamed
    /// @note Used by Channel affinity system to bind channels to specific drivers
    virtual fl::string getName() const FL_NO_EXCEPT { return fl::string::from_literal(""); }

    /// @brief Get driver capabilities (clockless, SPI, or both)
    /// @return Capabilities struct with bool flags for supported protocols
    /// @note Used by diagnostic logging to show which protocols each driver supports
    virtual Capabilities getCapabilities() const FL_NO_EXCEPT = 0;

    /// @brief Check if this driver can handle the given channel data
    /// @param data Channel data to check (chipset configuration, pin, timing)
    /// @return true if this driver can render the channel data, false otherwise
    /// @note Drivers must implement this to filter by chipset type (e.g., SPI-only, clockless-only)
    /// @note Used by ChannelManager to route channels to compatible drivers
    virtual bool canHandle(const ChannelDataPtr& data) const FL_NO_EXCEPT = 0;

    // ================================================================
    // #3186 declarative-capabilities surface — drivers publish data;
    // the base class implements the matching virtuals by delegating to
    // free fl::canMatch / fl::canMatchBulk against the published data.
    // ================================================================

    /// @brief Driver-wide capability descriptor (declarative form).
    /// @return Small constant-header descriptor; safe to return by value.
    /// @note Drivers SHOULD override to publish real protocol gates,
    ///       frequency ranges, clock-tree model, and flags. The default
    ///       synthesizes a minimal descriptor from getCapabilities() so
    ///       unmigrated drivers stay queryable but may match poorly.
    virtual DriverCapabilities getDriverCapabilities() const FL_NO_EXCEPT {
        Capabilities legacy = getCapabilities();
        DriverCapabilities caps;
        caps.supports_clockless = legacy.supportsClockless;
        caps.supports_spi       = legacy.supportsSpi;
        return caps;
    }

    /// @brief Per-resource group enumeration.
    /// @return Non-owning span into driver-owned storage.
    /// @note Drivers SHOULD override and return a span over a
    ///       `static constexpr PinGroup kGroups[N]` (or a member-owned
    ///       table built at construction). The default returns an empty
    ///       span — manager code falls back to legacy canHandle() for
    ///       unmigrated drivers.
    virtual fl::span<const PinGroup> getPinGroups() const FL_NO_EXCEPT {
        return fl::span<const PinGroup>();
    }

    /// @brief Predicate: can this driver match a (single- or multi-pin) request?
    /// @note Delegates to free fl::canMatch on the published capability
    ///       data (getDriverCapabilities / getPinGroups, which drivers
    ///       override). Non-virtual on purpose: as a virtual it sat in
    ///       every driver vtable, so the whole matcher linked into every
    ///       sketch even though nothing calls it (#4800).
    /// @note A single-pin request has exactly one bit set in
    ///       request.data_pins (use ChannelRequest::singlePin() factory).
    HandleResult canMatch(const ChannelRequest& request) const FL_NO_EXCEPT {
        return fl::canMatch(getDriverCapabilities(), getPinGroups(), request);
    }

    /// @brief Wait for driver to become READY
    /// @param timeoutMs Optional timeout in milliseconds (0 = no timeout)
    /// @return true if driver became READY, false if timeout occurred
    bool waitForReady(u32 timeoutMs = 1000) FL_NO_EXCEPT;
    bool waitForReadyOrDraining(u32 timeoutMs = 1000) FL_NO_EXCEPT;

    /// @brief Install the manager-owned poll-needed callback for ISR wakeups.
    ///
    /// Implementations that can signal from an ISR should store this callback
    /// and invoke it after updating their own state. Implementations without
    /// such a signal can ignore it; the manager will still make progress via
    /// bounded timeout slices.
    virtual void setPollNeededCallback(PollNeededCallback callback) FL_NO_EXCEPT {
        (void)callback;
    }

    /// @brief Block until this driver finishes any in-flight transmit.
    ///
    /// Compatibility hook for older direct-driver call sites. ChannelManager
    /// does not use per-driver wait primitives for its aggregate wait; it owns
    /// a single poll-needed wait signal and polls all active drivers after each
    /// signal or timeout slice.
    ///
    /// @param timeoutMs Optional timeout in milliseconds (0 = no timeout)
    /// @return true if driver became READY, false if timeout occurred
    virtual bool waitDone(u32 timeoutMs = 1000) FL_NO_EXCEPT {
        return waitForReady(timeoutMs);
    }

    /// @brief Virtual destructor
    virtual ~IChannelDriver() FL_NO_EXCEPT = default;

    /// Configure shared worker settings before transmission. Unsupported
    /// backends reject explicit requests rather than silently ignoring them.
    bool configureWorker(const WorkerConfig& config) FL_NO_EXCEPT;

    /// Snapshot worker evidence after serializing with transmission completion.
    /// Callers must not read diagnostics concurrently with show or configuration.
    WorkerDiagnostics workerDiagnostics() const FL_NO_EXCEPT;

private:
    // Keep default aggregate construction and configuration checks out of
    // unused vtable entries. Only S3 and stub implementations have a worker
    // backend; other platforms carry no worker vtable entries.
#if defined(FL_IS_ESP_32S3) || defined(FASTLED_STUB_IMPL)
    virtual
#endif
    bool configureWorkerImpl(const WorkerConfig&) FL_NO_EXCEPT;

#if defined(FL_IS_ESP_32S3) || defined(FASTLED_STUB_IMPL)
    virtual
#endif
    void fillWorkerDiagnostics(WorkerDiagnostics&) const FL_NO_EXCEPT;

protected:
    IChannelDriver() FL_NO_EXCEPT = default;

    // Non-copyable, non-movable
    IChannelDriver(const IChannelDriver&) FL_NO_EXCEPT = delete;
    IChannelDriver& operator=(const IChannelDriver&) FL_NO_EXCEPT = delete;
    IChannelDriver(IChannelDriver&&) FL_NO_EXCEPT = delete;
    IChannelDriver& operator=(IChannelDriver&&) FL_NO_EXCEPT = delete;

    FL_NO_INLINE bool waitForState(bool allowDraining, u32 timeoutMs) FL_NO_EXCEPT;
};

}  // namespace fl
