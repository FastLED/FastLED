// Host coverage for the production ESP event and TX rules.
// ok standalone: exercises the isolated ESP fetch transport rules.
#include "test.h"
#include "fl/net/http/fetch.h"
#include "platforms/esp/32/fetch/esp_fetch_rules.hpp"
namespace {
struct Transport {
    bool closed = false;
    int closes = 0;
    fl::u32 tick = 0;
    fl::u32 read_timeout = 0;
    int reads = 0;
    int complete_after = 0;
    bool in_callback = false;
    bool unsafe_close = false;
    bool cancel_on_read = false;
    bool pause_first = false;
    bool retry_last = false;
    fl::net::http::detail::FetchWorker* worker = nullptr;
    fl::u32 now() const { return tick; }
    bool complete() const { return complete_after > 0 && reads >= complete_after; }
    void timeout(fl::u32 ms) { read_timeout = ms; }
    int read();
    bool retry() const { return retry_last; }
    void close() { unsafe_close = unsafe_close || in_callback; closed = true; ++closes; }
};
int esp_http_client_get_status_code(Transport*) { return 200; }
int esp_http_client_set_timeout_ms(Transport* transport, int ms) { transport->read_timeout = ms; return 0; }
struct Event {
    int event_id = 4;
    Transport* client = nullptr;
    const char* header_key = nullptr;
    const char* header_value = nullptr;
    const void* data = "x";
    int data_len = 1;
};
int Transport::read() {
    ++reads; ++tick;
    retry_last = pause_first && reads == 1;
    if (retry_last) return 0;
    if (cancel_on_read && reads == 2) worker->cancel();
    Event event; event.client = this;
    in_callback = true;
    fl::platforms::detail::esp_fetch_event<3, 4>(*worker, &event, tick);
    in_callback = false;
    return 1;
}
}
FL_TEST_FILE(FL_FILEPATH) {
FL_TEST_CASE("ESP callbacks defer close until the SDK parser unwinds") {
    fl::net::http::detail::FetchWorker worker(0, 100);
    Transport transport;
    Event event; event.client = &transport;
    worker.cancel();
    fl::platforms::detail::esp_fetch_event<3, 4>(worker, &event, 1);
    FL_CHECK_FALSE(transport.closed);
    FL_CHECK_TRUE(worker.error != nullptr);
}
FL_TEST_CASE("ESP explicit reads stop perpetual chunks on cancellation or deadline") {
    for (bool cancel : {false, true}) {
        fl::net::http::detail::FetchWorker worker(0, 4);
        Transport transport; transport.worker = &worker;
        transport.cancel_on_read = cancel;
        FL_CHECK_FALSE(fl::platforms::detail::esp_fetch_read_body(worker, transport));
        FL_CHECK_TRUE(transport.closed);
        FL_CHECK_EQ(transport.closes, 1);
        FL_CHECK_FALSE(transport.unsafe_close);
        FL_CHECK_LE(transport.reads, 4);
        FL_CHECK_TRUE(worker.error != nullptr);
    }
}
FL_TEST_CASE("ESP body polling tolerates a read timeout before the request deadline") {
    fl::net::http::detail::FetchWorker worker(0, 4);
    Transport transport; transport.worker = &worker;
    transport.pause_first = true;
    transport.complete_after = 2;
    FL_CHECK_TRUE(fl::platforms::detail::esp_fetch_read_body(worker, transport));
    FL_CHECK_TRUE(fl::platforms::detail::esp_fetch_read_retry(-0x7007, 0, 0x7007, 11, 110));
    FL_CHECK_TRUE(fl::platforms::detail::esp_fetch_read_retry(0, 0, 0x7007, 11, 110));
    FL_CHECK_FALSE(fl::platforms::detail::esp_fetch_read_retry(-1, 107, 0x7007, 11, 110));
    FL_CHECK_FALSE(fl::platforms::detail::esp_fetch_read_retry(0, 107, 0x7007, 11, 110));
    FL_CHECK_GT(transport.reads, 1);
    FL_CHECK_FALSE(worker.body.empty());
    FL_CHECK_TRUE(transport.closed);
}
FL_TEST_CASE("ESP response error cleanup happens outside its parser callback") {
    fl::net::http::detail::FetchWorker worker(0, 100);
    Transport transport; transport.worker = &worker;
    Event event; event.client = &transport; event.event_id = 3;
    transport.in_callback = true;
    fl::platforms::detail::esp_fetch_event<3, 4>(worker, &event, 1);
    transport.in_callback = false;
    FL_CHECK_FALSE(transport.closed);
    FL_CHECK_FALSE(fl::platforms::detail::esp_fetch_read_body(worker, transport));
    FL_CHECK_TRUE(transport.closed);
    FL_CHECK_FALSE(transport.unsafe_close);
    FL_CHECK_EQ(transport.reads, 0);
}
FL_TEST_CASE("ESP TX buffer fits request line and longest header") {
    fl::net::http::RequestOptions options;
    fl::net::http::detail::FetchUrl url("https://example.com/a?q=1");
    FL_CHECK_EQ(fl::platforms::detail::esp_fetch_tx_size(options, url), 512);
    options.headers["X-Large"] = fl::string(1000, 'v');
    FL_CHECK_EQ(fl::platforms::detail::esp_fetch_tx_size(options, url),
                url.path.size() + 3 + 12 + 7 + 1000 + 4 + 64);
    options.headers["X-Large"] = fl::string(17000, 'v');
    FL_CHECK_EQ(fl::platforms::detail::esp_fetch_tx_size(options, url), 0);
    options.headers.clear();
    fl::net::http::detail::FetchUrl long_path("https://example.com/" + fl::string(2000, 'p'));
    FL_CHECK_GE(fl::platforms::detail::esp_fetch_tx_size(options, long_path), size_t(2100));
}
}
