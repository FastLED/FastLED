// Host-side tests for the fl::net::wifi connection API (FastLED#3576
// Phase 6). The host build has no WiFi silicon, so this exercises the
// stub contract: every call must be a safe no-op reporting UNSUPPORTED
// — sketches using the API must run unmodified on WiFi-less targets.

#include "test.h"
#include "fl/net/wifi.h"
#include "platforms/esp/32/net/wifi_sta_join.h"

FL_TEST_FILE(FL_FILEPATH) {

FL_TEST_CASE("wifi station replacement ignores old events and bounds retries") {
    using fl::net::wifi::Status;
    fl::platforms::WifiStaJoin join;
    join.begin();
    FL_CHECK_TRUE(join.started());
    join.associated();
    join.gotIp();
    FL_CHECK_TRUE(join.keepConnection(true));
    FL_CHECK_FALSE(join.keepConnection(false));
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);

    join.begin();
    FL_CHECK_FALSE(join.disconnected());
    join.gotIp();
    FL_CHECK_EQ(join.mRetries, 0u);
    FL_CHECK_EQ(join.mStatus, Status::CONNECTING);
    // A second caller can replace a join before its START was dispatched.
    join.begin();
    FL_CHECK_FALSE(join.started());
    FL_CHECK_FALSE(join.disconnected());
    FL_CHECK_TRUE(join.started());
    for (unsigned i = 0; i < 6; ++i) {
        FL_CHECK_TRUE(join.disconnected());
    }
    FL_CHECK_FALSE(join.disconnected());
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    join.begin();
    FL_CHECK_TRUE(join.started());
    join.associated();
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);

    join.begin();
    join.failed();
    --join.mPendingStarts; // esp_wifi_start failed: no START will arrive.
    FL_CHECK_FALSE(join.disconnected());
    join.begin();
    FL_CHECK_TRUE(join.started());
    join.mRequested = false; // stop() before a late GOT_IP.
    join.mStatus = Status::IDLE;
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::IDLE);
    join.begin();
    FL_CHECK_TRUE(join.started());
    join.associated();
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
}

FL_TEST_CASE("wifi station ignores events between unlocked driver steps") {
    using fl::net::wifi::Status;
    fl::platforms::WifiStaJoin join;
    join.begin();
    join.associated(); // Old network while the driver is stopping.
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTING);
    FL_CHECK_FALSE(join.disconnected());
    FL_REQUIRE_TRUE(join.started());
    join.gotIp(); // An old queued IP event is not a new association.
    FL_CHECK_EQ(join.mStatus, Status::CONNECTING);
    join.associated();
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
    join.stop(); // Publish stop before any SDK teardown call.
    join.associated();
    join.gotIp();
    FL_CHECK_FALSE(join.started());
    FL_CHECK_FALSE(join.disconnected());
    FL_CHECK_EQ(join.mStatus, Status::IDLE);
    join.begin();
    join.begin(); // A previous START can still be queued during replacement.
    FL_CHECK_FALSE(join.started());
    join.associated();
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTING);
    FL_CHECK_TRUE(join.started());
}

FL_TEST_CASE("wifi observes external station without owning reconnect") {
    using fl::net::wifi::Status;
    fl::platforms::WifiStaJoin join;
    FL_CHECK_FALSE(join.started());
    join.associated();
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
    FL_CHECK_FALSE(join.disconnected());
    FL_CHECK_NE(join.mStatus, Status::CONNECTED);
}

FL_TEST_CASE("wifi observes an external join after its own join failed") {
    using fl::net::wifi::Status;
    fl::platforms::WifiStaJoin join;
    join.mStatus = Status::AP_ACTIVE;
    FL_CHECK_FALSE(join.disconnected()); // A failed external attempt.
    FL_CHECK_EQ(join.mStatus, Status::AP_ACTIVE);
    join.begin();
    FL_REQUIRE_TRUE(join.started());
    for (unsigned i = 0; i < 6; ++i) {
        FL_CHECK_TRUE(join.disconnected());
    }
    FL_CHECK_FALSE(join.disconnected());
    FL_CHECK_FALSE(join.disconnected());
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    join.associated(); // BleWifi joins with new credentials, without a restart.
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
}

FL_TEST_CASE("wifi stop boundary separates external and replacement events") {
    using fl::net::wifi::Status;
    fl::platforms::WifiStaJoin join;
    join.associated();
    join.gotIp();
    join.stop();
    join.expectStop();
    join.associated();
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::IDLE);
    join.stopped();
    join.associated();
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
    join.begin(true);
    FL_CHECK_FALSE(join.started()); // External queued START before our stop.
    join.expectStop();
    join.associated();
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTING);
    FL_CHECK_EQ(join.mRetries, 0u);
    join.stopped();
    join.mPreparing = false;
    FL_REQUIRE_TRUE(join.started());
    join.associated();
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
    join.stop();
    join.stopped();
    join.begin();
    FL_REQUIRE_TRUE(join.started());
}

FL_TEST_CASE("wifi failed and AP-only teardown reject stale station events") {
    using fl::net::wifi::Status;
    fl::platforms::WifiStaJoin join;
    join.begin();
    join.failed(true);
    --join.mPendingStarts;
    join.associated();
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::FAILED);
    join.stop(); // AP-only: no station STOP event is promised.
    FL_CHECK_FALSE(join.started()); // A later external station can start.
    join.associated();
    join.gotIp();
    FL_CHECK_EQ(join.mStatus, Status::CONNECTED);
    join.begin();
    join.expectStop();
    FL_CHECK_FALSE(join.started()); // Never join before the old STOP boundary.
}

FL_TEST_CASE("wifi external stop relinquishes reconnect ownership") {
    fl::platforms::WifiStaJoin join;
    join.begin();
    FL_REQUIRE_TRUE(join.started());
    join.associated();
    join.gotIp();
    join.stopped(); // An unrequested stop comes from the external owner.
    FL_CHECK_FALSE(join.mRequested);
    FL_CHECK_FALSE(join.started());
    join.associated();
    join.gotIp();
    FL_CHECK_FALSE(join.disconnected());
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
