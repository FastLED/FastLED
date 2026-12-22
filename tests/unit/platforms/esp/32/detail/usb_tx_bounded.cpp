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
    fl::u32 nowMs = 100;
    fl::u32 perCallCostMs = 0;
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
            nowMs += waitMs;
            return 0;
        }
        int n = static_cast<int>(len);
        if (n > capacity) {
            n = capacity;
        }
        captured.append(reinterpret_cast<const char*>(src), static_cast<size_t>(n));
        capacity -= n;
        nowMs += perCallCostMs;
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
        tx.nowMs, state.timeoutMs(),
        [&]() { return tx.connected; },
        [&]() { return tx.nowMs; },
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
        tx.nowMs, state.timeoutMs(),
        [&]() { return tx.connected; },
        [&]() { return tx.nowMs; },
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
        tx.nowMs, state.timeoutMs(),
        [&]() { return tx.connected; },
        [&]() { return tx.nowMs; },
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
        tx.nowMs, state.timeoutMs(),
        [&]() { return tx.connected; },
        [&]() { return tx.nowMs; },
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
        tx.nowMs, state.timeoutMs(),
        [&]() { return tx.connected; },
        [&]() { return tx.nowMs; },
        [&](const fl::u8* s, size_t l, fl::u32 w) { return tx.write(s, l, w); });
    FL_CHECK_EQ(n3, 700u);
    FL_CHECK(!state.isStalled());
    FL_REQUIRE_EQ(tx.waitHistory.size(), 2u);
    FL_CHECK_EQ(tx.waitHistory[0], 0u);   // probe succeeds
    FL_CHECK_EQ(tx.waitHistory[1], 20u);  // normal budget restored
    FL_CHECK_EQ(tx.captured, big);
}

FL_TEST_CASE("usb_tx_bounded: single overall deadline bounds slow partial chunks (#5678)") {
    fl::detail::UsbTxState state(20, false);
    MockTransport tx;
    tx.connected = true;
    tx.capacity = 1000;
    tx.perCallCostMs = 15;  // each chunk burns 15ms of the 20ms overall deadline

    fl::string data(1500, 'S');
    const fl::u32 t0 = tx.nowMs;
    const size_t n = fl::detail::writeUsbBounded(
        state,
        fl::span<const fl::u8>(reinterpret_cast<const fl::u8*>(data.c_str()), data.size()),
        500,
        t0, state.timeoutMs(),
        [&]() { return tx.connected; },
        [&]() { return tx.nowMs; },
        [&](const fl::u8* s, size_t l, fl::u32 w) { return tx.write(s, l, w); });
    // Chunk 1 gets 20ms (takes 15ms), chunk 2 gets remaining 5ms (takes 15ms -> elapsed=30 >= 20),
    // chunk 3 sees deadline expired and latches stalled without issuing another blocking call.
    FL_CHECK_EQ(n, 1000u);
    FL_CHECK(state.isStalled());
    FL_REQUIRE_EQ(tx.waitHistory.size(), 2u);
    FL_CHECK_EQ(tx.waitHistory[0], 20u);
    FL_CHECK_EQ(tx.waitHistory[1], 5u);
}

FL_TEST_CASE("usb_tx_bounded: zero timeout preserves multi-chunk writes when capacity exists (#5678)") {
    fl::detail::UsbTxState state(0, false);
    MockTransport tx;
    tx.connected = true;
    tx.capacity = 2048;

    fl::string big(700, 'Z');
    const size_t n = fl::detail::writeUsbBounded(
        state,
        fl::span<const fl::u8>(reinterpret_cast<const fl::u8*>(big.c_str()), big.size()),
        512,
        tx.nowMs, state.timeoutMs(),
        [&]() { return tx.connected; },
        [&]() { return tx.nowMs; },
        [&](const fl::u8* s, size_t l, fl::u32 w) { return tx.write(s, l, w); });
    FL_CHECK_EQ(n, 700u);
    FL_CHECK(!state.isStalled());
    FL_REQUIRE_EQ(tx.waitHistory.size(), 2u);
    FL_CHECK_EQ(tx.waitHistory[0], 0u);
    FL_CHECK_EQ(tx.waitHistory[1], 0u);
    FL_CHECK_EQ(tx.captured, big);
}

FL_TEST_CASE("usb_tx_bounded: concurrent progress prevents stale stall latch (#5678)") {
    fl::detail::UsbTxState state(20, false);
    const fl::u8 data[8] = {'c'};
    const size_t n = fl::detail::writeUsbBounded(
        state, fl::span<const fl::u8>(data, sizeof(data)), 512,
        100u, 20u,
        []() { return true; },
        []() { return 120u; },
        [&](const fl::u8*, size_t, fl::u32) -> fl::i32 {
            // Simulate a concurrent task accepting bytes while this write timed out.
            state.recordProgress();
            return 0;
        });
    FL_CHECK_EQ(n, 0u);
    FL_CHECK(!state.isStalled());

    // Direct CAS invariant: latch with stale generation fails, latch with current generation succeeds.
    const fl::u32 g0 = state.writeGen();
    const fl::u32 g1 = state.recordProgress();
    FL_CHECK_NE(g0, g1);
    FL_CHECK(!state.latchStalledIfUnchanged(g0));
    FL_CHECK(!state.isStalled());
    FL_CHECK(state.latchStalledIfUnchanged(g1));
    FL_CHECK(state.isStalled());
    // Re-latching same generation remains true; subsequent progress clears it atomically.
    FL_CHECK(state.latchStalledIfUnchanged(g1));
    const fl::u32 g2 = state.recordProgress();
    FL_CHECK_NE(g1, g2);
    FL_CHECK(!state.isStalled());
}

FL_TEST_CASE("usb_tx_bounded: driver error exits cleanly without spinning (#5678)") {
    fl::detail::UsbTxState state{};
    MockTransport tx;
    tx.connected = true;
    tx.errorCode = -1;
    const fl::u8 data[8] = {'e'};
    const size_t n = fl::detail::writeUsbBounded(
        state, fl::span<const fl::u8>(data, sizeof(data)), 512,
        tx.nowMs, state.timeoutMs(),
        [&]() { return tx.connected; },
        [&]() { return tx.nowMs; },
        [&](const fl::u8* s, size_t l, fl::u32 w) { return tx.write(s, l, w); });
    FL_CHECK_EQ(n, 0u);
    FL_CHECK_EQ(tx.calls, 1);
    FL_CHECK(!state.isStalled());
}

FL_TEST_CASE("usb_tx_bounded: flush timeout clamps to configured TX timeout (#5681)") {
    fl::detail::UsbTxState state{};
    // Default TX timeout is 20ms; default UART-style fl::flush(1000) clamps to 20ms.
    FL_CHECK_EQ(fl::detail::clampUsbFlushTimeoutMs(state, 1000), fl::detail::kDefaultUsbTxTimeoutMs);
    // Explicit shorter caller timeout (including 0) is preserved.
    FL_CHECK_EQ(fl::detail::clampUsbFlushTimeoutMs(state, 5), 5u);
    FL_CHECK_EQ(fl::detail::clampUsbFlushTimeoutMs(state, 0), 0u);
    // Custom higher TX timeout is honored up to the requested flush timeout.
    state.setTimeoutMs(75);
    FL_CHECK_EQ(fl::detail::clampUsbFlushTimeoutMs(state, 1000), 75u);
    FL_CHECK_EQ(fl::detail::clampUsbFlushTimeoutMs(state, 40), 40u);
    // Zero-block mode clamps flush to 0ms as well.
    state.setTimeoutMs(0);
    FL_CHECK_EQ(fl::detail::clampUsbFlushTimeoutMs(state, 1000), 0u);
}
