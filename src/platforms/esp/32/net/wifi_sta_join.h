#pragma once

// IWYU pragma: private

#include "fl/net/wifi.h"

namespace fl {
namespace platforms {

// Invariants: mRequested alone owns retries; mApUp alone records the AP.
// Association/IP events are trusted after our FIFO barrier, or the bounded
// stop-post failure fallback (which still requires association before IP).
// Each caller teardown/start advances mGeneration; only its matching barrier
// can unblock events and kick one join. Older barriers and raw START/STOP events
// cannot consume a newer request. No counters guess which module emitted START.
// Raw lifecycle events cannot distinguish a delayed owned start/stop from an
// external restart. While we own retries, retain ownership for either case.
// The caller serializes these updates with the event callback.
struct WifiStaJoin {
    net::wifi::Status mStatus = net::wifi::Status::IDLE;
    unsigned mRetries = 0;
    unsigned mGeneration = 0;
    bool mRequested = false;
    bool mAssociated = false;
    bool mApUp = false;
    bool mPendingBarrier = false;

    bool keepConnection(bool sameCredentials) FL_NO_EXCEPT {
        if (!sameCredentials || mStatus != net::wifi::Status::CONNECTED) { return false; }
        mRequested = true;
        mRetries = 0;
        return true;
    }

    void setApUp(bool up) FL_NO_EXCEPT {
        mApUp = up;
        if (!mRequested && !mAssociated &&
            (mStatus == net::wifi::Status::IDLE || mStatus == net::wifi::Status::AP_ACTIVE)) {
            mStatus = up ? net::wifi::Status::AP_ACTIVE : net::wifi::Status::IDLE;
        }
    }

    unsigned begin() FL_NO_EXCEPT {
        ++mGeneration;
        mPendingBarrier = true;
        mAssociated = false;
        mRequested = true;
        mStatus = net::wifi::Status::CONNECTING;
        mRetries = 0;
        return mGeneration;
    }

    bool barrier(unsigned generation) FL_NO_EXCEPT {
        if (!mPendingBarrier || generation != mGeneration) { return false; }
        mPendingBarrier = false;
        return mRequested && mStatus == net::wifi::Status::CONNECTING;
    }

    void barrierPostFailed(unsigned generation) FL_NO_EXCEPT {
        if (generation != mGeneration) { return; }
        if (mRequested) {
            failed(true);
        } else if (mStatus == net::wifi::Status::IDLE ||
                   mStatus == net::wifi::Status::AP_ACTIVE) {
            // No marker will arrive after stop's timeout. Require a fresh
            // association before IP, but do not hide later external joins.
            mPendingBarrier = false;
        }
    }

    void started() FL_NO_EXCEPT {
        // An untagged START cannot revoke an accepted owned join.
    }

    void stopped() FL_NO_EXCEPT {
        if (mPendingBarrier || mRequested) { return; }
        mAssociated = false;
        // Teardown notifications cannot hide a failed caller operation.
        if (mStatus == net::wifi::Status::CONNECTING ||
            mStatus == net::wifi::Status::CONNECTED ||
            mStatus == net::wifi::Status::IDLE ||
            mStatus == net::wifi::Status::AP_ACTIVE) {
            mStatus = mApUp ? net::wifi::Status::AP_ACTIVE : net::wifi::Status::IDLE;
        }
    }

    void associated() FL_NO_EXCEPT {
        if (!mPendingBarrier) {
            mAssociated = true;
            mStatus = net::wifi::Status::CONNECTING;
        }
    }

    unsigned stop() FL_NO_EXCEPT {
        ++mGeneration;
        mPendingBarrier = true;
        mRequested = false;
        mAssociated = false;
        mApUp = false;
        mStatus = net::wifi::Status::IDLE;
        return mGeneration;
    }

    // A failed teardown still needs its barrier to drain old driver events.
    void failed(bool staleEvents = false) FL_NO_EXCEPT {
        mPendingBarrier = staleEvents;
        mAssociated = false;
        mRequested = false;
        mStatus = net::wifi::Status::FAILED;
    }

    bool disconnected() FL_NO_EXCEPT {
        if (mPendingBarrier) { return false; }
        if (!mRequested) {
            if (mAssociated || mStatus != net::wifi::Status::FAILED) {
                mStatus = mApUp ? net::wifi::Status::AP_ACTIVE : net::wifi::Status::IDLE;
            }
            mAssociated = false;
            return false;
        }
        if (mRetries == 6) { failed(); return false; }
        mAssociated = false;
        ++mRetries;
        mStatus = net::wifi::Status::CONNECTING;
        return true;
    }

    void gotIp() FL_NO_EXCEPT {
        if (!mPendingBarrier && mAssociated && mStatus == net::wifi::Status::CONNECTING) {
            mRetries = 0;
            mStatus = net::wifi::Status::CONNECTED;
        }
    }
};

} // namespace platforms
} // namespace fl
