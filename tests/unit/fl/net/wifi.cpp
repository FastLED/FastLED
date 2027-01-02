// Host tests for the Wi-Fi API stub and the ESP32 station lifecycle reducer.
#include "test.h"
#include "fl/net/wifi.h"
#include "fl/stl/array.h"
#include "platforms/esp/32/net/wifi_sta_join.h"

namespace { // Anonymous namespace for wifi
// Hardware/API actions append events; delivery may interleave with calls but
// always removes the FIFO head. The queue's request tags independently identify
// which private barrier is allowed to kick a join (raw STARTs never are).
struct WifiOrdering {
    enum Kind { Start, Stop, Associate, Ip, Disconnect, Barrier };
    struct Event { Kind mKind; unsigned mRequest; };
    fl::platforms::WifiStaJoin mJoin;
    fl::array<Event, 24> mQueue{};
    unsigned mCount = 0;
    unsigned mRequest = 0;
    unsigned mLastKick = 0;
    bool mWaiting = false;
    bool mRunning = false;
    bool mDriverAssociated = false;
    bool mAp = false;
    bool mFailed = false;

    void append(Kind kind, unsigned request = 0) {
        mQueue[mCount++] = {kind, request};
    }
    void deliver() {
        using fl::net::wifi::Status;
        const Event event = mQueue[0];
        for (unsigned i = 1; i < mCount; ++i) { mQueue[i - 1] = mQueue[i]; }
        --mCount;
        const bool requested = mJoin.mRequested;
        switch (event.mKind) {
        case Barrier: {
            const bool current = mWaiting && event.mRequest == mRequest;
            const bool kick = mJoin.barrier(event.mRequest);
            FL_CHECK_EQ(kick, current && requested);
            if (current) { mWaiting = false; }
            if (kick) {
                FL_CHECK_NE(mLastKick, event.mRequest);
                mLastKick = event.mRequest;
                // The closed driver may deliver its lifecycle events after our
                // marker. They cannot cancel this accepted join or its retries.
                mJoin.started();
                mJoin.stopped();
                FL_CHECK_TRUE(mJoin.mRequested);
                FL_CHECK_EQ(mJoin.mStatus, Status::CONNECTING);
            }
            break;
        }
        case Start: mJoin.started(); break;
        case Stop: mJoin.stopped(); break;
        case Associate:
            mJoin.associated();
            if (!mWaiting) { mFailed = false; }
            break;
        case Ip: mJoin.gotIp(); break;
        case Disconnect:
            FL_CHECK_EQ(mJoin.disconnected(), requested && !mWaiting);
            if (!requested && !mWaiting && !mFailed) {
                FL_CHECK_EQ(mJoin.mStatus, mAp ? Status::AP_ACTIVE : Status::IDLE);
            }
            break;
        }
        FL_CHECK_EQ(mJoin.mPendingBarrier, mWaiting);
        if (mFailed) { FL_CHECK_EQ(mJoin.mStatus, Status::FAILED); }
        if (mWaiting) { FL_CHECK_FALSE(mJoin.mAssociated); }
        if (mJoin.mStatus == Status::CONNECTED) {
            FL_CHECK_FALSE(mWaiting);
            FL_CHECK_TRUE(mJoin.mAssociated);
        }
    }
    void action(unsigned action) {
        if (action == 0) { // Own connect, including replacement of a queued start.
            mFailed = false;
            ++mRequest; mWaiting = true;
            FL_CHECK_EQ(mJoin.begin(), mRequest);
            if (mRunning) { append(Stop); }
            append(Start);
            append(Barrier, mRequest);
            mRunning = true; mDriverAssociated = false;
        } else if (action == 1 && !mRunning) { // External start.
            append(Start); mRunning = true; mDriverAssociated = false;
        } else if (action == 2 && mRunning) { // External stop.
            append(Stop); mRunning = false; mDriverAssociated = false;
        } else if (action == 3 && mRunning && !mDriverAssociated) {
            append(Associate); mDriverAssociated = true;
        } else if (action == 4 && mDriverAssociated) { append(Ip);
        } else if (action == 5 && mRunning) {
            append(Disconnect); mDriverAssociated = false;
        } else if (action == 6) { // Own stop, followed by its private FIFO barrier.
            mFailed = false;
            ++mRequest; mWaiting = true;
            FL_CHECK_EQ(mJoin.stop(), mRequest);
            mAp = false;
            if (mRunning) { append(Stop); }
            append(Barrier, mRequest);
            mRunning = false; mDriverAssociated = false;
        } else if (action == 7 || action == 8) {
            mAp = action == 7; mJoin.setApUp(mAp);
        } else if (action == 9 && mCount != 0) { deliver();
        } else if (action == 10) { // Own start fails after synchronous teardown.
            ++mRequest; mWaiting = true; mFailed = true;
            FL_CHECK_EQ(mJoin.begin(), mRequest);
            if (mRunning) { append(Stop); }
            mJoin.failed(true);
            append(Barrier, mRequest);
            mRunning = false; mDriverAssociated = false;
        } else if (action == 11 && mWaiting && !mJoin.mRequested && !mFailed) {
            // Queue-full timeout after stop must not hide future external joins.
            mJoin.barrierPostFailed(mRequest);
            mWaiting = false;
        }
        FL_CHECK_EQ(mJoin.mApUp, mAp);
        FL_CHECK_EQ(mJoin.mPendingBarrier, mWaiting);
        if (mFailed) { FL_CHECK_EQ(mJoin.mStatus, fl::net::wifi::Status::FAILED); }
    }
};

void checkWifiOrderings(const WifiOrdering &state, unsigned depth) {
    if (depth == 0) {
        WifiOrdering drained = state;
        while (drained.mCount != 0) { drained.deliver(); }
        return;
    }
    for (unsigned action = 0; action < 12; ++action) {
        WifiOrdering next = state;
        next.action(action);
        checkWifiOrderings(next, depth - 1);
    }
}
} // anonymous namespace

FL_TEST_FILE(FL_FILEPATH) {

FL_TEST_CASE("wifi late lifecycle events preserve owned retries") {
    using fl::net::wifi::Status;
    fl::platforms::WifiStaJoin join;
    FL_REQUIRE_TRUE(join.barrier(join.begin()));
    join.started(); join.stopped();
    FL_CHECK_TRUE(join.mRequested);
    FL_CHECK_EQ(join.mStatus, Status::CONNECTING);
    join.associated(); join.gotIp();
    join.started(); join.stopped();
    FL_CHECK_TRUE(join.mRequested);
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
    FL_CHECK_TRUE(join.disconnected());
}

FL_TEST_CASE("wifi failed stop marker permits later external joins") {
    using fl::net::wifi::Status;
    fl::platforms::WifiStaJoin join;
    const unsigned generation = join.stop();
    join.barrierPostFailed(generation);
    FL_CHECK_FALSE(join.mPendingBarrier);
    join.gotIp(); // An old IP alone still cannot resurrect a stopped station.
    FL_CHECK_EQ(join.mStatus, Status::IDLE);
    join.started(); join.associated(); join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
}

FL_TEST_CASE("wifi: failed lifecycle event posting cannot leave a join connecting") {
    using fl::net::wifi::Status;
    fl::platforms::WifiStaJoin join;
    const unsigned old = join.begin();
    const unsigned current = join.begin();
    join.barrierPostFailed(old);
    FL_CHECK_EQ(join.mStatus, Status::CONNECTING);
    join.barrierPostFailed(current);
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    FL_CHECK_FALSE(join.mRequested);
    join.associated();
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    FL_CHECK_FALSE(join.barrier(current));
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    const unsigned next = join.begin();
    FL_CHECK_TRUE(join.barrier(next));
}

FL_TEST_CASE("wifi all short FIFO orderings preserve lifecycle invariants") {
    // All 248,832 five-action words, including failed stop marker delivery.
    checkWifiOrderings(WifiOrdering{}, 5);
}

FL_TEST_CASE("wifi failed teardown and AP recovery keep failure visible") {
    using fl::net::wifi::Status;
    fl::platforms::WifiStaJoin join;
    const unsigned generation = join.begin();
    join.failed(true);
    join.stopped(); // Queued teardown before the FIFO marker.
    join.setApUp(true); // Successful AP recovery must not erase the failure.
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    FL_CHECK_FALSE(join.barrier(generation));
    join.stopped(); // An external/late STOP after the marker also keeps FAILED.
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    join.setApUp(false); // Failed AP recovery must preserve FAILED as well.
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    join.associated(); join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
}

FL_TEST_CASE("wifi adopts an unchanged external connection") {
    fl::platforms::WifiStaJoin join;
    join.started(); join.associated(); join.gotIp();
    join.mRetries = 4;
    FL_REQUIRE_TRUE(join.keepConnection(true));
    FL_CHECK_TRUE(join.mRequested);
    FL_CHECK_EQ(join.mRetries, 0u);
    FL_CHECK_EQ(join.mGeneration, 0u); // No driver restart/barrier.
    FL_CHECK_TRUE(join.disconnected());
}

FL_TEST_CASE("wifi external lifecycle cannot consume an owned join") {
    fl::platforms::WifiStaJoin join;
    const unsigned first = join.begin();
    join.started(); // External START queued before our STOP.
    join.stopped();
    join.started(); // Actual first owned START.
    const unsigned second = join.begin(); // Second quick caller before barrier.
    FL_CHECK_FALSE(join.barrier(first));
    join.stopped(); join.started();
    FL_CHECK_TRUE(join.barrier(second));
    FL_CHECK_FALSE(join.barrier(second)); // Exactly one connect kick.
    join.associated(); join.gotIp();
    FL_CHECK_EQ(join.mStatus, fl::net::wifi::Status::CONNECTED);
}

FL_TEST_CASE("wifi external station termination preserves the access point") {
    using fl::net::wifi::Status;
    fl::platforms::WifiStaJoin join;
    join.setApUp(true);
    join.associated();
    FL_CHECK_FALSE(join.disconnected());
    FL_CHECK_EQ(join.mStatus, Status::AP_ACTIVE);
    join.associated(); join.stopped();
    FL_CHECK_EQ(join.mStatus, Status::AP_ACTIVE);
    join.setApUp(false);
    join.associated(); join.stopped();
    FL_CHECK_EQ(join.mStatus, Status::IDLE);
    join.setApUp(true);
    const unsigned generation = join.begin();
    join.disconnected(); join.stopped();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTING);
    FL_CHECK_TRUE(join.barrier(generation));
}

FL_TEST_CASE("wifi stop and replacement reject old association and IP events") {
    using fl::net::wifi::Status;
    fl::platforms::WifiStaJoin join;
    join.associated(); join.gotIp();
    const unsigned stopped = join.stop();
    join.associated(); join.gotIp(); join.started(); join.stopped();
    FL_CHECK_EQ(join.mStatus, Status::IDLE);
    const unsigned replacement = join.begin();
    FL_CHECK_FALSE(join.barrier(stopped));
    join.associated(); join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTING);
    FL_REQUIRE_TRUE(join.barrier(replacement));
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTING);
    join.associated(); join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
    const unsigned stopAgain = join.stop();
    FL_CHECK_FALSE(join.barrier(stopAgain));
    join.associated(); join.gotIp(); // A later external join stays visible.
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
    FL_CHECK_FALSE(join.disconnected());
    FL_CHECK_EQ(join.mStatus, Status::IDLE);
}

FL_TEST_CASE("wifi bounded retries and failed teardown preserve later external joins") {
    using fl::net::wifi::Status;
    fl::platforms::WifiStaJoin join;
    FL_REQUIRE_TRUE(join.barrier(join.begin()));
    for (unsigned i = 0; i < 6; ++i) { FL_CHECK_TRUE(join.disconnected()); }
    FL_CHECK_FALSE(join.disconnected());
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    FL_CHECK_FALSE(join.disconnected());
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    join.associated(); join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
    const unsigned failed = join.begin();
    join.failed(true);
    join.associated(); join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    FL_CHECK_FALSE(join.barrier(failed));
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    join.started(); join.associated(); join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
    FL_CHECK_FALSE(join.disconnected());
}

FL_TEST_CASE("wifi sees external joins after both failure markers were lost") {
    using fl::net::wifi::Status;
    fl::platforms::WifiStaJoin join;
    const unsigned generation = join.begin();
    join.barrierPostFailed(generation); // The join's own marker.
    join.barrierPostFailed(generation); // The cleanup marker.
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    join.gotIp(); // A stale address alone proves nothing.
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    join.associated();
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
}

FL_TEST_CASE("wifi stub: status is UNSUPPORTED and calls are safe no-ops") {
    using namespace fl::net::wifi;

    FL_CHECK(status() == Status::UNSUPPORTED);
    FL_CHECK_FALSE(isConnected());

    FL_CHECK_FALSE(connectSta("ssid", "password"));
    FL_CHECK_FALSE(startAp("ap", "password", 1));
    stop(); // must not crash

    FL_CHECK(ipAddress().empty());
    FL_CHECK(apIpAddress().empty());
    FL_CHECK(status() == Status::UNSUPPORTED);
}

FL_TEST_CASE("wifi: toString covers every status") {
    using namespace fl::net::wifi;
    FL_CHECK_EQ(fl::string(toString(Status::UNSUPPORTED)), fl::string("UNSUPPORTED"));
    FL_CHECK_EQ(fl::string(toString(Status::IDLE)), fl::string("IDLE"));
    FL_CHECK_EQ(fl::string(toString(Status::CONNECTING)), fl::string("CONNECTING"));
    FL_CHECK_EQ(fl::string(toString(Status::CONNECTED)), fl::string("CONNECTED"));
    FL_CHECK_EQ(fl::string(toString(Status::FAILED)), fl::string("FAILED"));
    FL_CHECK_EQ(fl::string(toString(Status::AP_ACTIVE)), fl::string("AP_ACTIVE"));
}

}
