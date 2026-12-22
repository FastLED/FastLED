#include "test.h"
#include "fl/stl/span.h"
#include "fl/stl/string.h"
#include "fl/stl/vector.h"
#include "platforms/esp/32/detail/usb_tx_bounded.h" // ok platform headers - host unit test for bounded ESP32 USB TX logic (#5678).

namespace {
struct MockTransport {
    bool connected = true;
    int capacity = 0;
    int errorCode = 0;
    int calls = 0;
    bool disconnectDuringWrite = false;
    fl::vector<fl::u32> waitHistory;
    fl::string captured;

    fl::i32 write(const fl::u8* src, size_t len, fl::u32 waitMs) {
        ++calls;
        waitHistory.push_back(waitMs);
        if (disconnectDuringWrite) {
            connected = false;
            return 0;
        }
        if (errorCode < 0) {
            return errorCode;
        }
        if (capacity <= 0) {
            return 0;
        }
        int n = static_cast<int>(len);
        if (n > capacity) {
            n = capacity;
        }
        captured.append(reinterpret_cast<const char*>(src), static_cast<size_t>(n));
        capacity -= n;
        return n;
    }
};
}  // namespace

FL_TEST_CASE("usb_tx_bounded: disconnected drops immediately without calling driver (#5678)") {
    fl::detail::UsbTxState state{};
    state.setStalled(true);
    MockTransport tx;
    tx.connected = false;
    tx.capacity = 1024;
    const fl::u8 data[16] = {'x'};
    const size_t n = fl::detail::writeUsbBounded(
        state, fl::span<const fl::u8>(data, sizeof(data)), 512,
        [&]() { return tx.connected; },
        [&](const fl::u8* s, size_t l, fl::u32 w) { return tx.write(s, l, w); });
    FL_CHECK_EQ(n, 0u);
    FL_CHECK_EQ(tx.calls, 0);
    FL_CHECK(!state.isStalled());
}

FL_TEST_CASE("usb_tx_bounded: disconnect mid-write does not latch stalled (#5678)") {
    fl::detail::UsbTxState state{};
    MockTransport tx;
    tx.connected = true;
    tx.disconnectDuringWrite = true;
    const fl::u8 data[16] = {'d'};
    const size_t n = fl::detail::writeUsbBounded(
        state, fl::span<const fl::u8>(data, sizeof(data)), 512,
        [&]() { return tx.connected; },
        [&](const fl::u8* s, size_t l, fl::u32 w) { return tx.write(s, l, w); });
    FL_CHECK_EQ(n, 0u);
    FL_CHECK_EQ(tx.calls, 1);
    FL_CHECK(!state.isStalled());
}

FL_TEST_CASE("usb_tx_bounded: stalled write bounds wait, fast-drops, then self-heals (#5678)") {
    fl::detail::UsbTxState state{};
    FL_CHECK_EQ(state.timeoutMs(), fl::detail::kDefaultUsbTxTimeoutMs);
    MockTransport tx;
    tx.connected = true;
    tx.capacity = 10;  // partial write, then FIFO full

    const char* msg = "0123456789abcdefghij";
    const size_t n1 = fl::detail::writeUsbBounded(
        state, fl::span<const fl::u8>(reinterpret_cast<const fl::u8*>(msg), 20), 512,
        [&]() { return tx.connected; },
        [&](const fl::u8* s, size_t l, fl::u32 w) { return tx.write(s, l, w); });
    FL_CHECK_EQ(n1, 10u);
    FL_CHECK(state.isStalled());
    FL_REQUIRE_EQ(tx.waitHistory.size(), 2u);
    FL_CHECK_EQ(tx.waitHistory[0], 20u);
    FL_CHECK_EQ(tx.waitHistory[1], 20u);

    // Subsequent write while stalled must probe with 0ms wait.
    tx.calls = 0;
    tx.waitHistory.clear();
    const size_t n2 = fl::detail::writeUsbBounded(
        state, fl::span<const fl::u8>(reinterpret_cast<const fl::u8*>(msg), 20), 512,
        [&]() { return tx.connected; },
        [&](const fl::u8* s, size_t l, fl::u32 w) { return tx.write(s, l, w); });
    FL_CHECK_EQ(n2, 0u);
    FL_CHECK(state.isStalled());
    FL_REQUIRE_EQ(tx.waitHistory.size(), 1u);
    FL_CHECK_EQ(tx.waitHistory[0], 0u);

    // Host drains FIFO -> next write recovers automatically and sends >512B intact.
    tx.capacity = 2048;
    tx.calls = 0;
    tx.waitHistory.clear();
    tx.captured.clear();
    fl::string big(700, 'K');
    const size_t n3 = fl::detail::writeUsbBounded(
        state,
        fl::span<const fl::u8>(reinterpret_cast<const fl::u8*>(big.c_str()), big.size()),
        512,
        [&]() { return tx.connected; },
        [&](const fl::u8* s, size_t l, fl::u32 w) { return tx.write(s, l, w); });
    FL_CHECK_EQ(n3, 700u);
    FL_CHECK(!state.isStalled());
    FL_REQUIRE_EQ(tx.waitHistory.size(), 2u);
    FL_CHECK_EQ(tx.waitHistory[0], 0u);   // probe succeeds
    FL_CHECK_EQ(tx.waitHistory[1], 20u);  // normal budget restored
    FL_CHECK_EQ(tx.captured, big);
}

FL_TEST_CASE("usb_tx_bounded: driver error exits cleanly without spinning (#5678)") {
    fl::detail::UsbTxState state{};
    MockTransport tx;
    tx.connected = true;
    tx.errorCode = -1;
    const fl::u8 data[8] = {'e'};
    const size_t n = fl::detail::writeUsbBounded(
        state, fl::span<const fl::u8>(data, sizeof(data)), 512,
        [&]() { return tx.connected; },
        [&](const fl::u8* s, size_t l, fl::u32 w) { return tx.write(s, l, w); });
    FL_CHECK_EQ(n, 0u);
    FL_CHECK_EQ(tx.calls, 1);
    FL_CHECK(!state.isStalled());
}
