#pragma once
// IWYU pragma: private

#include "platforms/esp/32/fetch/esp_fetch_rules.h"
#include "fl/net/http/fetch_worker.h"
#include "fl/stl/cstring.h"

namespace fl { namespace platforms { namespace detail {

// Only the worker calls this handler. Never close from an SDK parser callback:
// fetch_headers/read may continue parsing or reading after the callback returns.
// The explicit worker loop observes these errors after the SDK call unwinds.
// The event constants/type are parameters so host tests use the same handler.
template<int HeaderEvent, int DataEvent, typename Event>
int esp_fetch_event(fl::net::http::detail::FetchWorker& state, Event* event,
                    fl::u32 now) FL_NO_EXCEPT {
    // Ignore lifecycle notifications; only headers/data mutate the response.
    if (event->event_id != HeaderEvent && event->event_id != DataEvent) return 0;
    if (state.cancelled.load()) state.fail("Request cancelled");
    if (state.expired(now)) state.fail("Request timeout");
    if (!state.error && event->event_id == HeaderEvent) {
        if (!event->header_key || !event->header_value) state.fail("Invalid response header");
        else {
            fl::string key(event->header_key), value(event->header_value);
            if (key.size() != fl::strlen(event->header_key) || value.size() != fl::strlen(event->header_value))
                state.fail("Response header allocation failed");
            else state.header(key, value);
        }
    } else if (!state.error && event->event_id == DataEvent) {
        // IDF publishes status only after its last header callback. Check the
        // declared length before the first body allocation, with that status.
        if (state.check_body_length(esp_http_client_get_status_code(event->client)))
            state.append(fl::span<const char>(static_cast<const char*>(event->data), event->data_len));
    }
    // Shorten the next read to the remaining deadline. On error, make any
    // remaining header read return promptly without freeing its parser context.
    esp_http_client_set_timeout_ms(event->client, state.error ? 1 :
        static_cast<fl::i32>(state.timeout - (now - state.start)));
    return state.error ? -1 : 0;
}


// Each read decodes at most one byte, rather than letting IDF's internal
// fill loop wait for an entire buffer while the caller has already cancelled.
// All transport cleanup happens here, outside SDK callbacks, on the worker.
template<typename Transport>
bool esp_fetch_read_body(fl::net::http::detail::FetchWorker& state,
                         Transport& transport) FL_NO_EXCEPT {
    while (!state.error && !transport.complete()) {
        fl::u32 now = transport.now();
        if (state.cancelled.load()) state.fail("Request cancelled");
        if (state.expired(now)) state.fail("Request timeout");
        if (state.error) break;
        fl::u32 remaining = state.timeout - (now - state.start);
        transport.timeout(remaining < 250 ? remaining : 250);
        int received = transport.read();
        if (received <= 0 && !transport.retry()) break;
    }
    bool complete = !state.error && transport.complete();
    transport.close();
    return complete;
}


} } } // namespace fl::platforms::detail
