// IWYU pragma: private

/// @file ble_rp.cpp.hpp
/// @brief Arduino-Pico BTstack BLE GATT transport for RP2350W.

#pragma once

#include "fl/net/ble.h"
#include "platforms/arm/rp/is_rp.h"

#if FL_BLE_AVAILABLE && defined(FL_IS_RP2350)

#include "fl/log/log.h"
#include "fl/net/ble_notify_sender.h"
#include "fl/remote/transport/serial.h"
#include "fl/stl/cctype.h"
#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/move.h"
#include "fl/stl/singleton.h"
#include "fl/stl/static_assert.h"
#include "fl/stl/string.h"
#include "fl/stl/string_view.h"
#include "fl/stl/unique_ptr.h"

// IWYU pragma: begin_keep
#include <BTstackLib.h>
#include <BluetoothLock.h>
#include <ble/att_server.h>
// IWYU pragma: end_keep

namespace fl {
namespace net {
namespace ble {

// Every BTstack callback runs with the CYW43 async-context lock held, from a
// low-priority interrupt. Application-side entry points take the same lock
// through Arduino-Pico's BluetoothLock, so everything below is serialized and
// needs no atomics (fl::atomic is not a real atomic on RP).

struct TransportState {
    fl::string ring_buffer[8];
    int head = 0;
    int tail = 0;
    fl::string last_tx_value;
};

static void onNotificationReady(void*); // ok no noexcept

// BTstack side of BleNotifySender.
struct RpNotifyStack {
    // BTstack links this into the connection until it can send.
    btstack_context_callback_registration_t registration = {};
    u16 tx_handle = 0;

    bool requestToSend(u16 link) FL_NO_EXCEPT {
        registration.callback = onNotificationReady;
        const u8 result =
            att_server_request_to_send_notification(&registration, link);
        if (result != ERROR_CODE_SUCCESS) {
            FL_WARN("[BLE RP] notification scheduling failed: " << (static_cast<unsigned>(result)));
        }
        return result == ERROR_CODE_SUCCESS;
    }

    size_t maxPayload(u16 link) FL_NO_EXCEPT {
        const u16 mtu = att_server_get_mtu(link);
        return mtu > 3 ? static_cast<size_t>(mtu - 3) : 20;
    }

    bool notify(u16 link, const u8* data, size_t size) FL_NO_EXCEPT {
        return att_server_notify(link, tx_handle, data,
                                 static_cast<u16>(size)) == ERROR_CODE_SUCCESS;
    }
};

using RpNotifySender = BleNotifySender<RpNotifyStack>;
FL_STATIC_ASSERT(RpNotifySender::kNoLink == HCI_CON_HANDLE_INVALID,
                 "sender and BTstack must agree on the invalid handle");

struct RpBleRuntime {
    TransportState* active = nullptr;
    // Outlives any one transport: BTstack may still hold the registration
    // after destroyTransport().
    RpNotifySender sender;
    u16 rx_handle = 0;
    // BTstack has no call to remove a GATT service, so it is added once.
    bool gatt_registered = false;
    // BTstack keeps a pointer to the advertising data.
    u8 adv_data[31] = {};
};

RpBleRuntime& rpBleRuntime() FL_NO_EXCEPT {
    return fl::Singleton<RpBleRuntime>::instance();
}

static void onNotificationReady(void*) { // ok no noexcept
    RpNotifySender& sender = rpBleRuntime().sender;
    const u32 dropped = sender.dropped();
    sender.onSendReady();
    if (sender.dropped() != dropped) {
        FL_WARN("[BLE RP] dropping undeliverable response");
    }
}

static int nextRingIndex(int index) FL_NO_EXCEPT {
    return (index + 1) % 8;
}

static int onGattWrite(u16, u8* data, u16 size) { // ok no noexcept
    RpBleRuntime& runtime = rpBleRuntime();
    TransportState* state = runtime.active;
    if (state == nullptr || !runtime.sender.connected() || data == nullptr ||
        size == 0) {
        return 0;
    }

    const int next_head = nextRingIndex(state->head);
    if (next_head == state->tail) {
        FL_WARN("[BLE RP] RX queue full, dropping message");
        return 0;
    }
    fl::string incoming;
    incoming.reserve(size);
    for (u16 i = 0; i < size; ++i) {
        incoming.push_back(static_cast<char>(data[i]));
    }
    state->ring_buffer[state->head] = fl::move(incoming);
    state->head = next_head;
    return 0;
}

static u16 onGattRead(u16, u8* buffer, u16 buffer_size) { // ok no noexcept
    TransportState* state = rpBleRuntime().active;
    if (state == nullptr || buffer == nullptr) {
        return 0;
    }
    const u16 copy_size = static_cast<u16>(
        state->last_tx_value.size() < buffer_size ? state->last_tx_value.size() : buffer_size);
    for (u16 i = 0; i < copy_size; ++i) {
        buffer[i] = static_cast<u8>(state->last_tx_value[i]);
    }
    return copy_size;
}

static void onConnected(BLEStatus status, BLEDevice* device) { // ok no noexcept
    RpBleRuntime& runtime = rpBleRuntime();
    if (status != BLE_STATUS_OK || device == nullptr) {
        return;
    }
    if (runtime.active == nullptr) {
        // Raced with destroyTransport(); do not strand the peer on a dead link.
        gap_disconnect(device->getHandle());
        return;
    }
    runtime.sender.connect(device->getHandle());
}

static void onDisconnected(BLEDevice* device) { // ok no noexcept
    // Runs even with no active transport: the closing link may still hold the
    // send registration.
    if (device != nullptr) {
        rpBleRuntime().sender.disconnect(device->getHandle());
    }
}

// Flags plus complete local name, the same layout BTstack.setup() builds.
static void setAdvertisedName(RpBleRuntime& runtime, const fl::string& name) {
    u8* out = runtime.adv_data;
    *out++ = 2;
    *out++ = 0x01;
    *out++ = 0x02;
    *out++ = static_cast<u8>(name.size() + 1);
    *out++ = 0x09;
    for (size_t i = 0; i < name.size(); ++i) {
        *out++ = static_cast<u8>(name[i]);
    }
    BTstack.setAdvData(static_cast<u16>(out - runtime.adv_data), runtime.adv_data);
}

TransportState* createTransport(const char* device_name) FL_NO_EXCEPT {
    RpBleRuntime& runtime = rpBleRuntime();
    if (runtime.active != nullptr || device_name == nullptr || *device_name == '\0') {
        return nullptr;
    }

    // A legacy advertisement holds 31 bytes, 5 of them headers. BTstack.setup()
    // copies the name into a buffer of that size without checking.
    constexpr size_t kMaxNameLength = sizeof(runtime.adv_data) - 5;
    fl::string name(device_name);
    if (name.size() > kMaxNameLength) {
        name = name.substr(0, kMaxNameLength);
        FL_WARN("[BLE RP] device name truncated to: " << name);
    }

    auto holder = fl::make_unique<TransportState>();
    if (!runtime.gatt_registered) {
        UUID service_uuid(FL_BLE_SERVICE_UUID);
        UUID rx_uuid(FL_BLE_CHAR_RX_UUID);
        UUID tx_uuid(FL_BLE_CHAR_TX_UUID);

        BTstack.addGATTService(&service_uuid);
        runtime.rx_handle = BTstack.addGATTCharacteristicDynamic(
            &rx_uuid, ATT_PROPERTY_WRITE | ATT_PROPERTY_WRITE_WITHOUT_RESPONSE, 1);
        runtime.sender.stack().tx_handle = BTstack.addGATTCharacteristicDynamic(
            &tx_uuid, ATT_PROPERTY_READ | ATT_PROPERTY_NOTIFY, 2);
        BTstack.setGATTCharacteristicWrite(onGattWrite);
        BTstack.setGATTCharacteristicRead(onGattRead);
        BTstack.setBLEDeviceConnectedCallback(onConnected);
        BTstack.setBLEDeviceDisconnectedCallback(onDisconnected);
        // Powers the radio up. Nothing can call back into us before
        // advertising starts below, so this needs no lock.
        BTstack.setup(name.c_str());
        runtime.gatt_registered = true;
    }

    {
        BluetoothLock lock;
        runtime.active = holder.get();
        setAdvertisedName(runtime, name);
        // setup() configures advertising but does not start it.
        BTstack.startAdvertising();
    }
    FL_WARN("[BLE RP] GATT server started: " << name);
    return holder.release();
}

void destroyTransport(TransportState* state) FL_NO_EXCEPT {
    if (state == nullptr) {
        return;
    }
    fl::unique_ptr<TransportState> holder(state);
    RpBleRuntime& runtime = rpBleRuntime();
    BluetoothLock lock;
    if (runtime.active != state) {
        return;
    }
    runtime.active = nullptr;
    BTstack.stopAdvertising();
    if (runtime.sender.connected()) {
        gap_disconnect(runtime.sender.link());
    }
    runtime.sender.detach();
}

StatusInfo queryStatus(const TransportState* state) FL_NO_EXCEPT {
    StatusInfo info;
    if (state == nullptr) {
        return info;
    }
    RpBleRuntime& runtime = rpBleRuntime();
    BluetoothLock lock;
    info.connected = runtime.active == state && runtime.sender.connected();
    info.connectedCount = info.connected ? 1 : 0;
    info.txCharExists = runtime.sender.stack().tx_handle != 0;
    info.txValueLen = static_cast<int>(state->last_tx_value.size());
    info.ringHead = state->head;
    info.ringTail = state->tail;
    return info;
}

fl::pair<fl::function<fl::optional<fl::json>()>, fl::function<void(const fl::json&)>>
getTransportCallbacks(TransportState* state) FL_NO_EXCEPT {
    auto request_source = [state]() -> fl::optional<fl::json> {
        if (state == nullptr) {
            return fl::nullopt;
        }
        fl::string raw;
        {
            BluetoothLock lock;
            if (state->tail == state->head) {
                return fl::nullopt;
            }
            // Move, so no string storage is shared with the callback side.
            raw = fl::move(state->ring_buffer[state->tail]);
            state->tail = nextRingIndex(state->tail);
        }
        fl::string_view view = raw;
        if (view.starts_with("REMOTE: ")) {
            view.remove_prefix(8);
        }
        while (!view.empty() && fl::isspace(view.front())) {
            view.remove_prefix(1);
        }
        while (!view.empty() && fl::isspace(view.back())) {
            view.remove_suffix(1);
        }
        if (view.empty()) {
            return fl::nullopt;
        }
        return fl::json::parse(fl::string(view));
    };

    auto response_sink = [state](const fl::json& response) {
        if (state == nullptr) {
            return;
        }
        fl::string value = formatJsonResponse(response, "REMOTE: ");
        RpBleRuntime& runtime = rpBleRuntime();
        BluetoothLock lock;
        state->last_tx_value = fl::move(value);
        if (runtime.active != state || !runtime.sender.connected()) {
            return;
        }
        if (!runtime.sender.push(state->last_tx_value.c_str(),
                                 state->last_tx_value.size())) {
            FL_WARN("[BLE RP] TX queue full, dropping response (" << (static_cast<unsigned>(state->last_tx_value.size())) << " bytes)");
        }
    };

    return {request_source, response_sink};
}

} // namespace ble
} // namespace net
} // namespace fl

#endif // FL_BLE_AVAILABLE && FL_IS_RP2350
