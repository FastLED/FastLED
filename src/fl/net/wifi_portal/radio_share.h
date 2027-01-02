#pragma once

/// @file fl/net/wifi_portal/radio_share.h
/// @brief How WifiPortal and Link share one Wi-Fi driver.

#include "fl/stl/atomic.h"
#include "fl/stl/mutex.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace net {
namespace wifi_portal {

/// One lock for every change to the Wi-Fi driver. The flags may be read without
/// it, but a decision based on them holds only while the lock is held.
///
/// Lock order: this lock, then the portal's state lock. Wi-Fi event callbacks
/// take only the state lock. The portal waits for this lock as long as needed.
/// Link waits for a limited time and then gives up, because its begin() may run
/// inside an event callback that the holder is waiting for.
class RadioShare {
  public:
    using Pause = void (*)();

    fl::recursive_mutex& mutex() FL_NO_EXCEPT { return mMutex; }

    /// Link's way in. Tries `tries` times with `pause` in between. Unlock mutex()
    /// after true.
    bool lockForLink(fl::u32 tries, Pause pause) FL_NO_EXCEPT {
        for (;;) {
            if (mMutex.try_lock()) return true;
            if (tries <= 1u) return false;
            --tries;
            pause();
        }
    }

    /// Reserve the driver for a Link worker. It waits while the portal is turning
    /// the driver off. Afterwards the portal leaves it on until removeLink().
    bool addLink(fl::u32 tries, Pause pause) FL_NO_EXCEPT {
        if (!lockForLink(tries, pause)) return false;
        ++mLinks;
        mMutex.unlock();
        return true;
    }
    void removeLink() FL_NO_EXCEPT { --mLinks; }
    bool hasLink() const FL_NO_EXCEPT { return mLinks.load() != 0u; }

    void setPortalActive(bool active) FL_NO_EXCEPT {
        mPortalActive.store(active);
        if (!active) mPortalOwnsSta.store(false);
    }
    void setPortalOwnsSta(bool owns) FL_NO_EXCEPT { mPortalOwnsSta.store(owns); }
    bool portalActive() const FL_NO_EXCEPT { return mPortalActive.load(); }
    bool portalOwnsSta() const FL_NO_EXCEPT { return mPortalOwnsSta.load(); }

  private:
    fl::recursive_mutex mMutex;
    fl::atomic<fl::u32> mLinks{0u};
    fl::atomic<bool> mPortalActive{false};
    fl::atomic<bool> mPortalOwnsSta{false};
};

}  // namespace wifi_portal
}  // namespace net
}  // namespace fl
