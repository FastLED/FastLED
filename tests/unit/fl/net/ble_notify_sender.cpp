// Host-side tests for the BLE notification lifecycle (FastLED#3955).
//
// FakeStack follows BTstack's att_server: the registration is linked into a
// per-connection list, submitting it while it is already linked is refused,
// and it leaves the list only when the callback runs or the connection drops.

#include "test.h"
#include "fl/net/ble_notify_sender.h"
#include "fl/stl/string.h"

namespace {

using fl::net::ble::BleNotifySender;

struct Peer {
    bool up = false;
    fl::string received;
};

struct Radio {
    Peer peers[2];
    int registration_owner = -1; // One registration, linked on one peer.
    size_t max_payload = 4;
    int refuse_notify = 0;
    int refused_requests = 0;
};

struct FakeStack {
    Radio *radio = nullptr;

    bool requestToSend(fl::u16 link) {
        if (!radio->peers[link].up || radio->registration_owner >= 0) {
            ++radio->refused_requests;
            return false;
        }
        radio->registration_owner = link;
        return true;
    }
    size_t maxPayload(fl::u16) { return radio->max_payload; }
    bool notify(fl::u16 link, const fl::u8 *data, size_t size) {
        if (radio->refuse_notify > 0) {
            --radio->refuse_notify;
            return false;
        }
        for (size_t i = 0; i < size; ++i) {
            radio->peers[link].received.push_back(static_cast<char>(data[i]));
        }
        return true;
    }
};

using Sender = BleNotifySender<FakeStack>;

FakeStack stackFor(Radio &radio) {
    FakeStack stack;
    stack.radio = &radio;
    return stack;
}

void connect(Radio &radio, Sender &sender, fl::u16 link) {
    radio.peers[link] = Peer();
    radio.peers[link].up = true;
    sender.connect(link);
}

void disconnect(Radio &radio, Sender &sender, fl::u16 link) {
    radio.peers[link].up = false;
    if (radio.registration_owner == link) {
        radio.registration_owner = -1;
    }
    sender.disconnect(link);
}

// One can-send-now event. Returns false when nothing asked to send.
bool ready(Radio &radio, Sender &sender) {
    if (radio.registration_owner < 0) {
        return false;
    }
    radio.registration_owner = -1;
    sender.onSendReady();
    return true;
}

void pump(Radio &radio, Sender &sender) {
    for (int i = 0; i < 100 && ready(radio, sender); ++i) {
    }
}

bool push(Sender &sender, const char *text) {
    return sender.push(text, fl::string(text).size());
}

FL_TEST_CASE("BleNotifySender - two responses before the first callback arrive whole and in order") {
    Radio radio;
    Sender sender(stackFor(radio));
    connect(radio, sender, 0);
    FL_CHECK(push(sender, "first-response\n"));
    FL_CHECK(push(sender, "second\n"));
    pump(radio, sender);
    FL_CHECK_EQ(radio.peers[0].received, "first-response\nsecond\n");
    FL_CHECK_EQ(radio.refused_requests, 0);
}

FL_TEST_CASE("BleNotifySender - link dropped with a pending registration does not block the next link") {
    Radio radio;
    Sender sender(stackFor(radio));
    connect(radio, sender, 0);
    push(sender, "stale-response");
    FL_REQUIRE(sender.registered());
    disconnect(radio, sender, 0);
    FL_CHECK_FALSE(sender.registered());

    connect(radio, sender, 0);
    FL_CHECK(push(sender, "fresh"));
    pump(radio, sender);
    FL_CHECK_EQ(radio.peers[0].received, "fresh");
}

FL_TEST_CASE("BleNotifySender - detach leaves the registration owned by the stack") {
    Radio radio;
    Sender sender(stackFor(radio));
    connect(radio, sender, 0);
    push(sender, "old transport");
    sender.detach();
    FL_CHECK(sender.registered());
    FL_CHECK_FALSE(push(sender, "nobody to send to"));

    // A new transport picks up a new peer while the old link is closing.
    connect(radio, sender, 1);
    FL_CHECK(push(sender, "new transport"));
    FL_CHECK_EQ(radio.refused_requests, 0);
    FL_CHECK_EQ(radio.registration_owner, 0);

    disconnect(radio, sender, 0);
    pump(radio, sender);
    FL_CHECK_EQ(radio.peers[0].received, "");
    FL_CHECK_EQ(radio.peers[1].received, "new transport");
}

FL_TEST_CASE("BleNotifySender - late callback after detach serves the new link, not the old") {
    Radio radio;
    Sender sender(stackFor(radio));
    connect(radio, sender, 0);
    push(sender, "old transport");
    sender.detach();
    connect(radio, sender, 1);
    push(sender, "new");
    FL_REQUIRE(ready(radio, sender));
    FL_CHECK_EQ(radio.peers[0].received, "");
    pump(radio, sender);
    FL_CHECK_EQ(radio.peers[1].received, "new");
}

FL_TEST_CASE("BleNotifySender - link dropped after detach releases the registration") {
    Radio radio;
    Sender sender(stackFor(radio));
    connect(radio, sender, 0);
    push(sender, "x");
    sender.detach();
    disconnect(radio, sender, 0);
    FL_CHECK_FALSE(sender.registered());
}

FL_TEST_CASE("BleNotifySender - another link's disconnect does not disturb the current one") {
    Radio radio;
    Sender sender(stackFor(radio));
    connect(radio, sender, 0);
    connect(radio, sender, 1);
    push(sender, "still here");
    disconnect(radio, sender, 0);
    FL_CHECK(sender.connected());
    pump(radio, sender);
    FL_CHECK_EQ(radio.peers[1].received, "still here");
}

FL_TEST_CASE("BleNotifySender - full queue refuses the newest response") {
    Radio radio;
    Sender sender(stackFor(radio));
    connect(radio, sender, 0);
    for (size_t i = 0; i < fl::net::ble::BleNotifyQueue::kCapacity; ++i) {
        FL_CHECK(push(sender, "ab"));
    }
    FL_CHECK_FALSE(push(sender, "overflow"));
    pump(radio, sender);
    FL_CHECK_EQ(radio.peers[0].received, "abababab");
}

FL_TEST_CASE("BleNotifySender - transient refusal retries, permanent refusal drops one payload") {
    Radio radio;
    Sender sender(stackFor(radio));
    connect(radio, sender, 0);
    radio.refuse_notify = Sender::kMaxRetries - 1;
    push(sender, "kept");
    pump(radio, sender);
    FL_CHECK_EQ(radio.peers[0].received, "kept");
    FL_CHECK_EQ(sender.dropped(), 0u);

    radio.refuse_notify = Sender::kMaxRetries;
    push(sender, "lost");
    push(sender, "+next");
    pump(radio, sender);
    FL_CHECK_EQ(radio.peers[0].received, "kept+next");
    FL_CHECK_EQ(sender.dropped(), 1u);
}

} // namespace
