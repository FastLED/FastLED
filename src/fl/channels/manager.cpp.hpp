/// @file bus_manager.cpp
/// @brief Implementation of unified channel bus manager

#include "fl/channels/manager.h"
#include "fl/channels/detail/wait_spin_budget.h"
#include "fl/channels/detail/driver_completion_wait.h"
#include "fl/stl/singleton.h"
#include "fl/log/log.h"
#include "fl/system/engine_events.h"
#include "fl/stl/chrono.h"
#include "fl/stl/algorithm.h"
#include "fl/stl/move.h"
#include "fl/system/trace.h"
#include "fl/task/executor.h"
#include "fl/net/network_detector.h"
#include "platforms/init_channel_driver.h"
#include "platforms/is_platform.h"
#include "fl/stl/noexcept.h"

namespace fl {

ChannelManager& ChannelManager::registry() FL_NO_EXCEPT {
    struct RegistryHolder {
        ChannelManager manager;
        RegistryHolder() FL_NO_EXCEPT {
            // The optional thunk is retained only when the registry itself is
            // used. Local manager instances must not replace the singleton
            // completion hook.
            detail::setManagedCompletionWait([](u32 timeoutMs) {
                return ChannelManager::registry().waitForReady(timeoutMs);
            });
        }
    };
    return Singleton<RegistryHolder>::instance().manager;
}

ChannelManager& ChannelManager::instance() FL_NO_EXCEPT {
    auto& out = registry();
    // Lazy initialization of platform-specific channel drivers
    // C++11 guarantees thread-safe static initialization
    static bool sInitialized = false; // okay static in header
    if (!sInitialized) {
        sInitialized = true;
#if FL_CHANNEL_DEFAULT_DRIVERS
        platforms::initChannelDrivers();
#endif
    }
    return out;
}

ChannelManager::ChannelManager() FL_NO_EXCEPT
    : mPollNeededCallback(&ChannelManager::notifyPollNeededThunk, this),
      mPollNeededSignal() {
    FL_DBG("ChannelManager: Initializing");

    // Register as frame event listener for per-frame reset
    EngineEvents::addListener(this);
}

ChannelManager::~ChannelManager() FL_NO_EXCEPT {
    FL_DBG("ChannelManager: Destructor called");

    // Remove self from EngineEvents listener list
    EngineEvents::removeListener(this);

    for (auto& entry : mDrivers) {
        if (entry.driver) {
            entry.driver->setPollNeededCallback(IChannelDriver::PollNeededCallback());
        }
    }

    // Shared drivers automatically cleaned up by shared_ptr destructors
}

void ChannelManager::notifyPollNeeded() FL_NO_EXCEPT {
    mPollNeededSignal.notify();
}

void ChannelManager::notifyPollNeededThunk(void* context) FL_NO_EXCEPT {
    if (context == nullptr) {
        return;
    }
    static_cast<ChannelManager*>(context)->notifyPollNeeded();
}

bool ChannelManager::waitForPollNeededSignal(u32 timeoutMs) FL_NO_EXCEPT {
    return mPollNeededSignal.wait(timeoutMs);
}

u32 ChannelManager::pollNeededWaitSliceMs(u32 startTime, u32 timeoutMs) const FL_NO_EXCEPT {
    constexpr u32 kPollNeededFallbackSliceMs = 1;
    if (timeoutMs == 0) {
        return kPollNeededFallbackSliceMs;
    }
    const u32 elapsed = millis() - startTime;
    if (elapsed >= timeoutMs) {
        return 0;
    }
    const u32 remaining = timeoutMs - elapsed;
    return remaining < kPollNeededFallbackSliceMs ? remaining : kPollNeededFallbackSliceMs;
}

FL_NO_INLINE FL_COLD bool ChannelManager::addDriverSlow(
    int priority,
    const fl::shared_ptr<IChannelDriver>& driver,
    const fl::string* engineName,
    AddDriverSlowReason reason) FL_NO_EXCEPT {
    if (reason == AddDriverSlowReason::NULL_DRIVER) {
        FL_WARN("ChannelManager::addDriver() - Null driver provided");
        return false;
    }
    if (reason == AddDriverSlowReason::EMPTY_NAME) {
        FL_WARN("ChannelManager::addDriver() - Engine has empty name (driver->getName() returned empty string)");
        return false;
    }

    for (const auto& entry : mDrivers) {
        if (entry.name == *engineName) {
            // True-duplicate fast path: same shared_ptr at same priority is
            // a no-op (legacy clockless controllers may pre-bind the same
            // driver singleton from many template instantiations). Skip the
            // replace flow entirely so we don't waitForReady() or emit a
            // spurious "Replacing" warning.
            if (entry.driver == driver && entry.priority == priority) {
                FL_DBG("ChannelManager::addDriver() - '" << engineName->c_str() << "' already registered at priority " << priority << " (idempotent no-op)");
                return false;
            }
            FL_DBG("ChannelManager: Waiting for all drivers to become READY before replacement");
            if (!waitForReady()) {
                return false;
            }
            FL_WARN("ChannelManager: Replacing driver '" << engineName->c_str() << "'");

            // Re-scan after waiting: task pumping in waitForReady() can run
            // callbacks, so do not retain an index or iterator across it.
            for (auto it = mDrivers.begin(); it != mDrivers.end(); ++it) {
                if (it->name != *engineName) {
                    continue;
                }
                FL_DBG("ChannelManager: Removing old driver '" << engineName->c_str() << "' (shared_ptr may delete)");
                it->driver->setPollNeededCallback(IChannelDriver::PollNeededCallback());
                mDrivers.erase(it);
                break;
            }
            return true;
        }
    }
    return true;
}

void ChannelManager::addDriver(int priority, fl::shared_ptr<IChannelDriver> driver) FL_NO_EXCEPT {
    if (!driver) {
        (void)addDriverSlow(priority, driver, nullptr, AddDriverSlowReason::NULL_DRIVER);
        return;
    }

    // Get driver name from the driver itself
    fl::string engineName = driver->getName();

    // Reject drivers with empty names
    if (engineName.empty()) {
        (void)addDriverSlow(priority, driver, &engineName, AddDriverSlowReason::EMPTY_NAME);
        return;
    }

    // A duplicate name takes the uncommon replacement/idempotency path.
    for (const auto& entry : mDrivers) {
        if (entry.name == engineName) {
            if (!addDriverSlow(priority, driver, &engineName, AddDriverSlowReason::DUPLICATE_NAME)) {
                return;
            }
            break;
        }
    }

    // Respect exclusive driver mode: auto-disable if name doesn't match exclusive driver
    bool enabled = true;  // Default: enabled
    if (!mExclusiveDriver.empty()) {
        enabled = (engineName == mExclusiveDriver);  // Only enable if matches exclusive driver
    }

    mDrivers.push_back({priority, driver, engineName, enabled});
    driver->setPollNeededCallback(mPollNeededCallback);
    mAllReady = false;  // The new driver may already be transmitting.

    // Build capability string for debug output. Gate the entire block behind
    // FASTLED_HAS_DBG because the `capStr` exists ONLY to feed the FL_DBG
    // line below. On release builds (FASTLED_HAS_DBG=0 — i.e. the default
    // SKETCH_HAS_LARGE_MEMORY=0 path AND any -DFASTLED_LOG_VERBOSITY=0
    // opt-in build via the gating in fl/log/log.h) the FL_DBG itself is a
    // no-op, but without this guard the `fl::string capStr` allocation +
    // two `if` branches still emitted code. See #2773 item 2.3 follow-up.
#if FASTLED_HAS_DBG
    IChannelDriver::Capabilities caps = driver->getCapabilities();
    fl::string capStr;
    if (caps.supportsClockless) {
        capStr += "CLOCKLESS";
    }
    if (caps.supportsSpi) {
        if (!capStr.empty()) capStr += "|";
        capStr += "SPI";
    }
    if (capStr.empty()) {
        capStr = "NONE";
    }

    FL_DBG("ChannelManager: Added driver '" << engineName.c_str() << "' (priority " << priority << ", caps: " << capStr.c_str() << ")");
#endif

    // Sort drivers by priority descending (higher values first) after each insertion
    // Higher priority values = higher precedence (e.g., priority 50 selected over priority 10)
    // Only 1-4 drivers expected — sort_small skips the quicksort_impl
    // instantiation entirely (see #2907 for the bloat motivation).
    fl::sort_small(mDrivers.begin(), mDrivers.end());
}

bool ChannelManager::removeDriver(fl::shared_ptr<IChannelDriver> driver) FL_NO_EXCEPT {
    if (!driver) {
        FL_WARN("ChannelManager::removeDriver() - Null driver provided");
        return false;
    }

    // Find the driver in the list
    bool found = false;
    for (size_t i = 0; i < mDrivers.size(); ++i) {
        if (mDrivers[i].driver == driver) {
            found = true;
            break;
        }
    }
    if (!found) {
        // Engine not found
        FL_WARN("ChannelManager::removeDriver() - Engine " << driver.get() << " not found in registry");
        return false;
    }

    // Wait for the driver to finish any active transfer before releasing it.
    if (!driver->waitForReady()) {
        FL_WARN("ChannelManager::removeDriver() - Timeout waiting for driver to become READY");
        return false;
    }

    // Re-scan after waiting: task pumping in waitForReady() can mutate mDrivers.
    for (size_t i = 0; i < mDrivers.size(); ++i) {
        if (mDrivers[i].driver == driver) {
            FL_DBG("ChannelManager: Removing driver '" << mDrivers[i].name << "'");

            mDrivers[i].driver->setPollNeededCallback(IChannelDriver::PollNeededCallback());

            // Remove using vector::erase (preserves sort order)
            mDrivers.erase(mDrivers.begin() + i);
            mAllReady = false;
            return true;  // Engine found and removed
        }
    }

    return false;
}

void ChannelManager::clearAllDrivers() FL_NO_EXCEPT {
    FL_DBG("ChannelManager: Waiting for all drivers to become READY before clearing");

    // Wait for all drivers to become READY before clearing
    // This prevents clearing drivers that are still transmitting
    if (!waitForReady()) {
        return;
    }

    FL_DBG("ChannelManager: Clearing " << mDrivers.size() << " drivers");

    for (auto& entry : mDrivers) {
        if (entry.driver) {
            entry.driver->setPollNeededCallback(IChannelDriver::PollNeededCallback());
        }
    }

    // Clear all drivers (shared_ptr handles cleanup automatically)
    mDrivers.clear();
    mAllReady = false;

    // Drop the exclusive-driver filter along with the registry it refers to.
    // Leaving it set would name a driver that no longer exists, and
    // addDriver() consults it -- so every driver registered afterwards would
    // arrive silently disabled, with no diagnostic and nothing to clear it.
    mExclusiveDriver.clear();
}

void ChannelManager::setDriverEnabled(const char* name, bool enabled) FL_NO_EXCEPT {
    if (!name) {
        FL_ERROR("ChannelManager::setDriverEnabled() - Null driver name provided");
        return;
    }

    bool found = false;
    for (auto& entry : mDrivers) {
        if (entry.name == name) {
            entry.enabled = enabled;
            found = true;
            FL_DBG("ChannelManager: Driver '" << name << "' " << (enabled ? "enabled" : "disabled"));
        }
    }

    if (!found) {
        FL_ERROR("ChannelManager::setDriverEnabled() - Driver '" << name << "' not found in registry");
    }
}

bool ChannelManager::setExclusiveDriver(Bus bus, fl::u8 which) FL_NO_EXCEPT {
    return setExclusiveDriverByName(busDriverName(bus, which));
}

bool ChannelManager::setExclusiveDriverByName(const char* name) FL_NO_EXCEPT {
    // Handle null or empty name: disable everything.
    if (!name || !name[0]) {
        FL_ERROR("ChannelManager::setExclusiveDriverByName() - Null or empty driver name provided");
        mExclusiveDriver.clear();
        for (auto& entry : mDrivers) {
            entry.enabled = false;
        }
        return false;
    }

    // Store exclusive driver name for forward compatibility.
    // When non-empty, addDriver() will auto-disable non-matching drivers.
    mExclusiveDriver = name;

    // Single-pass: enable only drivers matching the given name.
    bool found = false;
    for (auto& entry : mDrivers) {
        entry.enabled = (entry.name == name);
        found = found || entry.enabled;
    }

    if (!found) {
        FL_ERROR("ChannelManager::setExclusiveDriverByName() - Driver '" << name << "' not found in registry");
    }
    return found;
}

bool ChannelManager::setDriverPriority(const fl::string& name, int priority) FL_NO_EXCEPT {
    if (name.empty()) {
        FL_ERROR("ChannelManager::setDriverPriority() - Empty driver name provided");
        return false;
    }

    // Find driver and update priority
    bool found = false;
    for (auto& entry : mDrivers) {
        if (entry.name == name) {
            entry.priority = priority;
            found = true;
            FL_DBG("ChannelManager: Driver '" << name << "' priority changed to " << priority);
            break;
        }
    }

    if (!found) {
        FL_ERROR("ChannelManager::setDriverPriority() - Driver '" << name << "' not found in registry");
        return false;
    }

    // Re-sort drivers by priority (descending: higher values first).
    // 1-4 drivers expected here too — sort_small avoids the quicksort body.
    fl::sort_small(mDrivers.begin(), mDrivers.end());

    FL_DBG("ChannelManager: Engine list re-sorted after priority change");
    return true;
}

bool ChannelManager::isDriverEnabled(const IChannelDriver& driver) const FL_NO_EXCEPT {
    for (const auto& entry : mDrivers) {
        if (entry.driver.get() == &driver) {
            return entry.enabled;
        }
    }
    // Not registered by instance (e.g. replaced by a same-name driver).
    return isDriverEnabled(driver.getName().c_str());
}

bool ChannelManager::isDriverEnabled(const char* name) const FL_NO_EXCEPT {
    if (!name) {
        FL_ERROR("ChannelManager::isDriverEnabled() - Null driver name provided");
        return false;
    }

    for (const auto& entry : mDrivers) {
        if (entry.name == name) {
            return entry.enabled;
        }
    }

    FL_ERROR("ChannelManager::isDriverEnabled() - Driver '" << name << "' not found in registry");
    return false;
}

ChannelManager::DriverStatus ChannelManager::driverStatus(const fl::string& name) const FL_NO_EXCEPT {
    if (name.empty()) {
        return DriverStatus::NOT_REGISTERED;
    }
    for (const auto& entry : mDrivers) {
        if (entry.name == name) {
            return entry.enabled ? DriverStatus::STATUS_ENABLED
                                  : DriverStatus::STATUS_DISABLED;
        }
    }
    return DriverStatus::NOT_REGISTERED;
}

fl::size ChannelManager::getDriverCount() const FL_NO_EXCEPT {
    return mDrivers.size();
}

fl::span<const DriverInfo> ChannelManager::getDriverInfos() const FL_NO_EXCEPT {
    // Update cache with current driver state
    mCachedDriverInfo.clear();
    mCachedDriverInfo.reserve(mDrivers.size());

    for (const auto& entry : mDrivers) {
        // fl::string copy is cheap (shared pointer internally, no heap allocation)
        mCachedDriverInfo.push_back({
            entry.name,
            entry.priority,
            entry.enabled
        });
    }

    return mCachedDriverInfo;
}

fl::shared_ptr<IChannelDriver> ChannelManager::findDriverByName(const fl::string& name) const FL_NO_EXCEPT {
    if (name.empty()) {
        return fl::shared_ptr<IChannelDriver>();
    }
    for (const auto& entry : mDrivers) {
        if (entry.enabled && entry.name == name) {
            return entry.driver;
        }
    }
    return fl::shared_ptr<IChannelDriver>();
}

fl::shared_ptr<IChannelDriver> ChannelManager::getDriverByName(const fl::string& name) const FL_NO_EXCEPT {
    if (name.empty()) {
        FL_ERROR("ChannelManager::getDriverByName() - Empty driver name provided");
        return fl::shared_ptr<IChannelDriver>();
    }
    auto driver = findDriverByName(name);
    if (!driver) {
        FL_ERROR("ChannelManager::getDriverByName() - Driver '" << name.c_str() << "' not found or not enabled");
    }
    return driver;
}

fl::shared_ptr<IChannelDriver> ChannelManager::selectDriverForChannel(const ChannelDataPtr& data, const fl::string& affinity) FL_NO_EXCEPT {
    if (!data) {
        FL_ERROR("ChannelManager::selectDriverForChannel() - Null channel data");
        return fl::shared_ptr<IChannelDriver>();
    }

    // If affinity is specified, look up by name. Misses fall through to
    // priority dispatch below — per-frame logging is intentionally silent
    // here because `Channel::showPixels` now emits a one-shot, actionable
    // FL_ERROR with the enableDrivers<...>() / enableAllDrivers() hint
    // (#2455). Use `findDriverByName` (silent) rather than `getDriverByName`
    // (logs on miss) so the silent fall-through actually IS silent.
    do {
        if (affinity.empty()) {
            break;
        }
        auto driver = findDriverByName(affinity);
        if (!driver) {
            break;  // diagnostic emitted at the channel layer
        }
        if (!driver->canHandle(data)) {
            FL_WARN_ONCE("ChannelManager: Affinity driver '" << affinity << "' cannot handle channel data (chipset/bus mismatch). Falling back to AUTO/priority dispatch.");
            break;
        }
        if (!isDriverEnabled(*driver)) {
            break;  // disabled: fall back to an enabled driver (channel layer warns)
        }
        return driver;
    } while (false);

    auto driver = selectEnabledDriverForChannel(data);
    if (!driver) {
        FL_ERROR("ChannelManager: No compatible driver found for channel data");
    }
    return driver;
}

fl::shared_ptr<IChannelDriver> ChannelManager::selectEnabledDriverForChannel(const ChannelDataPtr& data) const FL_NO_EXCEPT {
    if (!data) {
        return fl::shared_ptr<IChannelDriver>();
    }
    // Drivers are kept sorted by priority, highest first.
    for (const auto& entry : mDrivers) {
        if (entry.enabled && entry.driver->canHandle(data)) {
            return entry.driver;
        }
    }
    return fl::shared_ptr<IChannelDriver>();
}

FL_NO_INLINE FL_COLD fl::shared_ptr<IChannelDriver>
ChannelManager::selectEnabledFallbackWithWarn(const IChannelDriver& wanted,
                                              const ChannelDataPtr& data,
                                              fl::span<u32, 2> lastWarnMs) const FL_NO_EXCEPT {
    auto fallback = selectEnabledDriverForChannel(data);
#if FL_HAS_WARN
    const u32 now = fl::millis();
    if (!fallback) {
        if (now - lastWarnMs[0] >= 1000u) {
            lastWarnMs[0] = now;
            FL_WARN("addLeds: driver '" << wanted.getName().c_str()
                    << "' is not enabled and no enabled driver can take this strip - dropping frame. "
                    "Fix: FastLED.setDriverEnabled(\"" << wanted.getName().c_str()
                    << "\", true), or drop the setExclusiveDriver() that disabled it.");
        }
        return fallback;
    }
    if (now - lastWarnMs[1] >= 1000u) {
        lastWarnMs[1] = now;
        FL_WARN("addLeds: driver '" << wanted.getName().c_str()
                << "' is not enabled - falling back to '" << fallback->getName().c_str()
                << "'. Fix: FastLED.setDriverEnabled(\"" << wanted.getName().c_str()
                << "\", true), or name the enabled bus in addLeds<..., fl::Bus::X>().");
    }
#else
    (void)wanted;
    (void)lastWarnMs;
#endif
    return fallback;
}


bool ChannelManager::waitForState(bool allowDraining, u32 timeoutMs) FL_NO_EXCEPT {
    const auto condition = [this, allowDraining]() {
        const auto state = poll().state;
        return state == IChannelDriver::DriverState::READY ||
               (allowDraining && state == IChannelDriver::DriverState::DRAINING);
    };
    // Tier 1: instant non-blocking check (avoid micros() / millis() cost on
    // the common already-ready path).
    if (condition()) {
        return true;
    }

    const u32 startTime = timeoutMs > 0 ? millis() : 0;

    // Tier 2: bounded microsecond spin (#2818). Catches short DMA tails
    // (APA102 small strips, WS2812B <=8 LEDs) without paying the >=1-tick
    // floor of the cooperator yield below. Budget is runtime-tunable via
    // FastLED.setWaitSpinBudgetUs(N); set to 0 to disable.
    {
        const u32 spinBudget = fl::detail::getWaitSpinBudgetUs();
        if (spinBudget > 0) {
            const u32 spinStart = fl::micros();
            while ((fl::micros() - spinStart) < spinBudget) {
                if (condition()) {
                    return true;
                }
                if (timeoutMs > 0 && (millis() - startTime) >= timeoutMs) {
                    FL_ERROR("ChannelManager: Timeout occurred while waiting for condition");
                    return false;
                }
            }
        }
    }

    while (!condition()) {
        // Check timeout if specified
        if (timeoutMs > 0 && (millis() - startTime >= timeoutMs)) {
            FL_ERROR("ChannelManager: Timeout occurred while waiting for condition");
            return false;  // Timeout occurred
        }

        const u32 sliceMs = pollNeededWaitSliceMs(startTime, timeoutMs);
        if (sliceMs == 0) {
            return false;
        }
        if (waitForPollNeededSignal(sliceMs)) {
            continue;
        }

        // Adaptive yield (refs #2815, generalizes the #2493 ESP32-P4 carve-out):
        //
        // The 1-tick (>=1 ms at CONFIG_FREERTOS_HZ=1000) floor only exists to
        // keep WiFi / lwIP / BT controller tasks alive while we are inside the
        // channel wait loop (#2254). When no radio is actually up, that floor
        // is pure timing drift -- visible as the regression reported in #2420
        // and as the per-frame cost the #2493 ESP32-P4 carve-out was avoiding.
        //
        // NetworkDetector::isAnyNetworkActive() is the runtime version of the
        // "is a radio up?" question. On non-ESP32 platforms and on ESP32-P4
        // (no radio silicon) it folds to a constant `false`, so this is
        // strictly a perf win for the common single-strip / no-WiFi case
        // without losing the WiFi-friendly behavior when a radio is active.
        if (fl::NetworkDetector::isAnyNetworkActive()) {
            // Radio active: keep WiFi/lwIP/BT alive with the deep yield.
            task::yield_system(250);
        } else {
            // No radio: fast yield, no FreeRTOS tick floor.
            task::yield_system(0);
        }
    }

    return true;  // Condition met
}

IChannelDriver::DriverState ChannelManager::poll() FL_NO_EXCEPT {
    // Poll all registered drivers and return aggregate state
    // Priority order: ERROR > BUSY > DRAINING > READY
    bool anyBusy = false;
    bool anyDraining = false;
    bool allReady = true;
    const char* firstError = nullptr;

    for (auto& entry : mDrivers) {
        IChannelDriver::DriverState result = entry.driver->poll();
        allReady = allReady && result.state == IChannelDriver::DriverState::READY;
        if (result.state == IChannelDriver::DriverState::BUSY) {
            anyBusy = true;
        } else if (result.state == IChannelDriver::DriverState::DRAINING) {
            anyDraining = true;
        }
        // Keep the first available message, even if an earlier error had none.
        if (result.state == IChannelDriver::DriverState::ERROR &&
            (!firstError || firstError[0] == '\0')) {
            firstError = result.error;
        }
    }

    // Only a poll that saw every driver READY may seed the cache (#5381).
    // Check the states, not the error text: DriverState(ERROR) has none.
    mAllReady = allReady;

    // Return error if any driver reported error
    if (firstError) {
        return IChannelDriver::DriverState(IChannelDriver::DriverState::ERROR, firstError);
    }

    if (anyBusy) {
        return IChannelDriver::DriverState(IChannelDriver::DriverState::BUSY);
    }
    if (anyDraining) {
        return IChannelDriver::DriverState(IChannelDriver::DriverState::DRAINING);
    }
    return IChannelDriver::DriverState(IChannelDriver::DriverState::READY);
}

bool ChannelManager::waitForReady(u32 timeoutMs) FL_NO_EXCEPT {
    bool ok = waitForState(false, timeoutMs);
    if (!ok) {
        FL_ERROR("ChannelManager: Timeout occurred while waiting for READY state");
    }
    return ok;
}

bool ChannelManager::waitForReadyOrDraining(u32 timeoutMs) FL_NO_EXCEPT {
    bool ok = waitForState(true, timeoutMs);
    if (!ok) {
        FL_ERROR("ChannelManager: Timeout occurred while waiting for READY or DRAINING state");
    }
    return ok;
}


void ChannelManager::onBeginFrame() FL_NO_EXCEPT {
    // #5381: synchronous drivers can already be READY in onEndFrame(), so
    // reuse that result until an enqueue, show() or registration clears it.
    // Async DMA drivers normally report DRAINING there; idle time between
    // frames does not set this cache, so they still need the READY poll here.
    if (mAllReady) {
        return;
    }
    waitForReady();  // Wait for all drivers to become READY before clearing previous frame state.
}

void ChannelManager::onEndFrame() FL_NO_EXCEPT {
    // Call show() on all drivers to trigger transmission
    // Channels have enqueued data directly to drivers during showPixels()
    // Now we trigger transmission by calling show() on each driver
    mAllReady = false;
    for (auto& entry : mDrivers) {
        if (entry.enabled) {
            entry.driver->show();
        }
    }
    waitForReadyOrDraining();
}

void ChannelManager::reset() FL_NO_EXCEPT {
    // Allow all channel drivers to clean up
    waitForReady();
    FL_DBG("ChannelManager: reset() - all drivers ready");
}

ChannelManager& channelManager() FL_NO_EXCEPT {
    return ChannelManager::instance();
}

} // namespace fl
