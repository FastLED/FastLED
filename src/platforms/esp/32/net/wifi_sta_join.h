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

    bool keepConnection(bool sameCredentials) const FL_NO_EXCEPT {
        return sameCredentials && mStatus == net::wifi::Status::CONNECTED;
    }

    void begin() FL_NO_EXCEPT {
        mRequested = true;
        mStatus = net::wifi::Status::CONNECTING;
        mRetries = 0;
        ++mPendingStarts;
    }

    bool started() FL_NO_EXCEPT {
        if (mPendingStarts == 0) {
            return false;
        }
        --mPendingStarts;
        return mRequested && mPendingStarts == 0 &&
            mStatus == net::wifi::Status::CONNECTING;
    }

    void failed() FL_NO_EXCEPT {
        mRequested = false;
        mStatus = net::wifi::Status::FAILED;
    }

    bool disconnected() FL_NO_EXCEPT {
        if (!mRequested || mPendingStarts != 0) {
            return false;
        }
        if (mRetries == 6) {
            failed();
            return false;
        }
        ++mRetries;
        mStatus = net::wifi::Status::CONNECTING;
        return true;
    }

    void gotIp() FL_NO_EXCEPT {
        if (mRequested && mPendingStarts == 0 &&
            mStatus == net::wifi::Status::CONNECTING) {
            mRetries = 0;
            mStatus = net::wifi::Status::CONNECTED;
        }
    }
};

} // namespace platforms
} // namespace fl
