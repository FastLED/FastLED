#pragma once

#include "fl/net/http/fetch_rules.h"
#include "fl/stl/atomic.h"
#include "fl/stl/move.h"
#include "fl/stl/span.h"

namespace fl { namespace net { namespace http { namespace detail {

/// Loop-thread admission control. A timed-out request keeps its slot until
/// its worker exits, bounding live DNS/TLS workers even when callers disappear.
struct FetchAdmission {
    bool occupied[2] = {false, false};
    int acquire() FL_NO_EXCEPT {
        for (int i = 0; i < 2; ++i) {
            if (!occupied[i]) { occupied[i] = true; return i; }
        }
        return -1;
    }
    void release(int index) FL_NO_EXCEPT {
        if (index >= 0 && index < 2) occupied[index] = false;
    }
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

    FetchWorker(u32 now, int ms) FL_NO_EXCEPT
        : start(now), timeout(ms > 0 ? static_cast<u32>(ms) : 5000) {}
    bool expired(u32 now) const FL_NO_EXCEPT { return now - start >= timeout; }
    void cancel() FL_NO_EXCEPT { cancelled.store(true); }
    bool fail(const char* message) FL_NO_EXCEPT { if (!error) error = message; return false; }
    bool header(const fl::string& name, const fl::string& value) FL_NO_EXCEPT {
        if (error) return false;
        if (name.empty() || has_line_break(name) || has_line_break(value)) return fail("Invalid response header");
        // Count every received field, including duplicates, not just map entries.
        const size_t remaining = kHeaderLimit - header_bytes;
        if (name.size() > remaining || value.size() > remaining - name.size() ||
            remaining - name.size() - value.size() < 4) return fail("Response exceeds 16 KiB header limit");
        header_bytes += name.size() + value.size() + 4;
        if (!framing.observe(name, value)) return fail("Conflicting HTTP response framing");
        if (framing.has_length && framing.length > kBodyLimit) return fail("Response exceeds 64 KiB body limit");
        fl::string lower(name);
        if (lower.size() != name.size()) return fail("Response header allocation failed");
        for (size_t i = 0; i < lower.size(); ++i) {
            if (lower[i] >= 'A' && lower[i] <= 'Z') lower[i] += 'a' - 'A';
        }
        if (!response.try_set_header(lower, value)) return fail("Response header allocation failed");
        auto stored = response.get_header(lower);
        if (!stored.has_value() || stored.value() != value) return fail("Response header allocation failed");
        return true;
    }
    bool append(fl::span<const char> data) FL_NO_EXCEPT {
        const size_t count = data.size();
        if (error) return false;
        if (cancelled.load()) return fail("Request cancelled");
        if (count > kBodyLimit - body.size()) return fail("Response exceeds 64 KiB body limit");
        size_t expected = body.size() + count;
        body.append(data.data(), count);
        if (body.size() != expected) return fail("Response body allocation failed");
        return true;
    }
    void finish_transport(int status, bool complete, const char* transport_error) FL_NO_EXCEPT {
        bool no_body = head || status == 204 || status == 304;
        // Preserve callback errors, then transport diagnostics. Framing is
        // meaningful only after successful transport and a received status line.
        if (transport_error) fail(transport_error);
        else if (status <= 0) fail("Missing HTTP status");
        else if (!no_body && !framing.has_length && !framing.chunked)
            fail("Response requires Content-Length or chunked framing");
        finish(status, complete);
    }
    void finish(int status, bool complete) FL_NO_EXCEPT {
        bool no_body = head || status == 204 || status == 304;
        if (!error && (!complete || (!no_body && framing.has_length && body.size() != framing.length)))
            fail("Truncated HTTP response");
        if (!error && cancelled.load()) fail("Request cancelled");
        response.set_status(status);
        if (!error && !no_body) response.set_body(fl::move(body));
        done.store(true);
    }
    // Called only from the task-pumping thread. A timeout rejects here even if
    // a system DNS call is still returning; the worker retains its own owner.
    bool deliver(fl::task::Promise<Response>& promise, u32 now) FL_NO_EXCEPT {
        if (expired(now)) {
            cancel();
            promise.complete_with_error(fl::task::Error("Request timeout"));
            return true;
        }
        if (!done.load()) return false;
        if (error) promise.complete_with_error(fl::task::Error(error));
        else promise.complete_with_value(fl::move(response));
        return true;
    }
    // One step of the polling task. Returns true when the worker is gone and
    // the promise is settled, so the caller can release the request.
    bool poll(fl::task::Promise<Response>& promise, u32 now) FL_NO_EXCEPT {
        // Read exited before done. In the other order the worker can set both
        // between the two reads, and the result would never be delivered.
        const bool gone = exited.load();
        if (!promise.is_completed()) deliver(promise, now);
        return gone;
    }
};

} } } } // namespace fl::net::http::detail
