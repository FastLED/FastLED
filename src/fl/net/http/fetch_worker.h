#pragma once

#include "fl/net/http/fetch_rules.h"
#include "fl/stl/atomic.h"
#include "fl/stl/span.h"

namespace fl { namespace net { namespace http { namespace detail {

/// Loop-thread admission control. A timed-out request keeps its slot until
/// its worker exits, bounding live DNS/TLS workers even when callers disappear.
struct FetchAdmission {
    bool occupied[2] = {false, false};
    int acquire() FL_NO_EXCEPT;
    void release(int index) FL_NO_EXCEPT;
};

/// ESP32 worker mailbox and response state machine. The worker alone mutates
/// response/error/body. Publishing done releases them to the loop's acquire.
/// Cancellation is atomic; it never frees storage still owned by the worker.
struct FetchWorker {
    static constexpr size_t kBodyLimit = 64 * 1024;
    static constexpr size_t kHeaderLimit = 16 * 1024;
    size_t header_bytes = 0;
    FetchFraming framing;
    Response response;
    fl::string body;
    const char* error = nullptr;
    // exited is the last thing a worker sets, after done and after its cleanup.
    fl::atomic<bool> done{false}, cancelled{false}, exited{false};
    u32 start, timeout;
    bool head = false;

    FetchWorker(u32 now, int ms) FL_NO_EXCEPT;
    bool expired(u32 now) const FL_NO_EXCEPT;
    void cancel() FL_NO_EXCEPT;
    bool fail(const char* message) FL_NO_EXCEPT;
    bool header(const fl::string& name, const fl::string& value) FL_NO_EXCEPT;
    bool check_body_length(int status) FL_NO_EXCEPT;
    bool append(fl::span<const char> data) FL_NO_EXCEPT;
    void finish_transport(int status, bool complete, const char* transport_error, u32 now) FL_NO_EXCEPT;
    void finish(int status, bool complete, u32 now) FL_NO_EXCEPT;
    // Called only from the task-pumping thread. Published worker outcomes take
    // precedence over the delivery clock; pending requests may time out here.
    bool deliver(fl::task::Promise<Response>& promise, u32 now) FL_NO_EXCEPT;
    // One step of the polling task. Returns true when the worker is gone and
    // the promise is settled, so the caller can release the request.
    bool poll(fl::task::Promise<Response>& promise, u32 now) FL_NO_EXCEPT;
};

} } } } // namespace fl::net::http::detail
