#pragma once

// IWYU pragma: private

#include "fl/net/wifi.h"

namespace fl {
namespace platforms {

// Caller serializes this state with its driver operations and event callback.
struct WifiStaJoin {
    net::wifi::Status mStatus = net::wifi::Status::IDLE;
    unsigned mPendingStarts = 0;
    unsigned mRetries = 0;
    bool mRequested = false;
    bool mAssociated = false;
    unsigned mPendingStops = 0;
    bool mBlocked = false;
    bool mPreparing = false;

    bool keepConnection(bool sameCredentials) const FL_NO_EXCEPT {
        return sameCredentials && mStatus == net::wifi::Status::CONNECTED;
    }

    void begin(bool preparing = false) FL_NO_EXCEPT {
        mPreparing = preparing;
        mBlocked = false;
        mAssociated = false;
        mRequested = true;
        mStatus = net::wifi::Status::CONNECTING;
        mRetries = 0;
        ++mPendingStarts;
    }

    bool started() FL_NO_EXCEPT {
        if (mPreparing && mPendingStarts == 1) { return false; }
        if (mPendingStarts == 0) {
            if (mPendingStops == 0) {
                mBlocked = false;
                mRequested = false;
            }
            return false;
        }
        --mPendingStarts;
        return mRequested && mPendingStops == 0 && mPendingStarts == 0 &&
            mStatus == net::wifi::Status::CONNECTING;
    }

    // STA_STOP drains old association/IP events before external joins are trusted.
    void expectStop() FL_NO_EXCEPT {
        ++mPendingStops;
    }

    void stopped() FL_NO_EXCEPT {
        if (mPendingStops == 0 && mPendingStarts == 0) {
            mRequested = false;
        }
        if (mPendingStops != 0) {
            --mPendingStops;
        }
        if (mPendingStops == 0) {
            mBlocked = false;
        }
        mAssociated = false;
        if (!mRequested && mStatus == net::wifi::Status::CONNECTED) {
            mStatus = net::wifi::Status::IDLE;
        }
    }

    void associated() FL_NO_EXCEPT {
        if (!mBlocked && mPendingStops == 0 && mPendingStarts == 0) {
            mAssociated = true;
            mStatus = net::wifi::Status::CONNECTING;
        }
    }

    void stop() FL_NO_EXCEPT {
        mPreparing = false;
        mBlocked = true;
        mRequested = false;
        mAssociated = false;
        mStatus = net::wifi::Status::IDLE;
    }

    // staleEvents: the driver was torn down, so old events may still be queued.
    // Otherwise a later join by another module must stay visible.
    void failed(bool staleEvents = false) FL_NO_EXCEPT {
        mBlocked = staleEvents;
        mAssociated = false;
        mPreparing = false;
        mRequested = false;
        mStatus = net::wifi::Status::FAILED;
    }

    bool disconnected() FL_NO_EXCEPT {
        if (mBlocked || mPendingStops != 0 || mPendingStarts != 0) {
            return false;
        }
        if (!mRequested) {
            if (mAssociated) {
                mStatus = net::wifi::Status::IDLE;
            }
            mAssociated = false;
            return false;
        }
        if (mRetries == 6) {
            failed();
            return false;
        }
        mAssociated = false;
        ++mRetries;
        mStatus = net::wifi::Status::CONNECTING;
        return true;
    }

    void gotIp() FL_NO_EXCEPT {
        if (!mBlocked && mPendingStops == 0 && mAssociated && mPendingStarts == 0 &&
            mStatus == net::wifi::Status::CONNECTING) {
            mRetries = 0;
            mStatus = net::wifi::Status::CONNECTED;
        }
    }
};

} // namespace platforms
} // namespace fl
