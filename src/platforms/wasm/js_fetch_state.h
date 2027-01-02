#pragma once
// IWYU pragma: private

// Portable request preparation and browser-main-thread -> task-thread mailbox.
#include "fl/net/http/fetch_worker.h"
#include "fl/stl/mutex.h"
#include "fl/stl/string_view.h"
#include "fl/stl/flat_map.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/thread.h"

namespace fl { namespace net { namespace http { namespace detail {

static constexpr size_t kWasmFetchBodyLimit = 16 * 1024 * 1024;

class WasmFetchOwner {
public:
    void bind() FL_NO_EXCEPT {
        fl::unique_lock<fl::mutex> lock(mMutex);
        if (!mBound) { mThread = fl::this_thread::get_id(); mBound = true; }
    }
    bool is_owner() FL_NO_EXCEPT {
        fl::unique_lock<fl::mutex> lock(mMutex);
        return mBound && mThread == fl::this_thread::get_id();
    }
private:
    fl::mutex mMutex;
    fl::thread_id mThread;
    bool mBound = false;
};

struct WasmFetchInput {
    fl::string url, headers;
    const char* error = nullptr;
    WasmFetchInput(const fl::string& address, const RequestOptions& opts) FL_NO_EXCEPT {
        if (!valid_request(opts, address)) { error = "Invalid HTTP request"; return; }
        FetchUrl parsed(address);
        if (!parsed.valid()) { error = parsed.error; return; }
        url = fl::move(parsed.address);
        if (url.empty()) { error = "URL allocation failed"; return; }
        for (const auto& h : opts.headers) {
            if (reserved_header(h.first)) continue;
            const size_t expected = headers.size() + h.first.size() + h.second.size() + 2;
            if (expected > FetchWorker::kHeaderLimit) { error = "Request headers too large"; return; }
            headers += h.first; headers += '\n';
            headers += h.second; headers += '\n';
            if (headers.size() != expected) { error = "Request header allocation failed"; return; }
        }
    }
};

class WasmFetchMailbox {
public:
    WasmFetchMailbox(u32 start, int timeout, size_t body_limit = kWasmFetchBodyLimit) FL_NO_EXCEPT
        : mStart(start), mTimeout(timeout > 0 ? static_cast<u32>(timeout) : 5000), mBodyLimit(body_limit) {}

    void success(int status, fl::string_view text, fl::string_view headers,
                 fl::span<const char> body) FL_NO_EXCEPT {
        fl::unique_lock<fl::mutex> lock(mMutex);
        if (mClosed || mReady) return;
        mReady = true;
        if (status < 100 || status > 599) { mError = "Invalid browser response status"; return; }
        if (body.size() > mBodyLimit) { mError = "Response exceeds configured browser body limit (16 MiB default)"; return; }
        if (headers.size() > FetchWorker::kHeaderLimit || text.size() > FetchWorker::kHeaderLimit) {
            mError = "Response metadata too large"; return;
        }
        mResponse.set_status(status);
        mResponse.set_status_text(fl::string(text.data(), text.size()));
        if (mResponse.status_text().size() != text.size()) { mError = "Response allocation failed"; return; }
        size_t pos = 0;
        while (pos < headers.size()) {
            size_t middle = headers.find('\n', pos);
            size_t end = middle == fl::string_view::npos ? middle : headers.find('\n', middle + 1);
            if (end == fl::string_view::npos) { mError = "Invalid browser response headers"; return; }
            fl::string name(headers.data() + pos, middle - pos);
            fl::string value(headers.data() + middle + 1, end - middle - 1);
            if (name.size() != middle - pos || value.size() != end - middle - 1 ||
                name.empty() || has_line_break(name) || has_line_break(value) ||
                !mResponse.try_set_header(name, value)) { mError = "Response header allocation failed"; return; }
            pos = end + 1;
        }
        fl::string bytes(body.data(), body.size());
        if (bytes.size() != body.size()) { mError = "Response body allocation failed"; return; }
        mResponse.set_body(fl::move(bytes));
    }

    void failure(const char* error) FL_NO_EXCEPT {
        fl::unique_lock<fl::mutex> lock(mMutex);
        if (mClosed || mReady) return;
        mError = error;
        mReady = true;
    }

    // Only the task-pumping thread touches the promise or invokes user code.
    bool ready(u32 now) FL_NO_EXCEPT {
        fl::unique_lock<fl::mutex> lock(mMutex);
        return mReady || now - mStart >= mTimeout;
    }
    bool deliver(fl::task::Promise<Response>& promise, u32 now) FL_NO_EXCEPT {
        fl::unique_lock<fl::mutex> lock(mMutex);
        if (mClosed) return true;
        if (now - mStart >= mTimeout) mError = "Request timeout";
        else if (!mReady) return false;
        mClosed = true;
        const char* error = mError;
        Response response = fl::move(mResponse);
        lock.unlock();
        if (error) promise.complete_with_error(fl::task::Error(error));
        else promise.complete_with_value(fl::move(response));
        return true;
    }
private:
    fl::mutex mMutex;
    u32 mStart, mTimeout;
    size_t mBodyLimit;
    bool mReady = false, mClosed = false;
    const char* mError = nullptr;
    Response mResponse;
};

// Requests can be created on coroutine pthreads. Only the sketch owner drains
// them. Remove before delivery so an awaiting completion callback can reenter
// this pump without redispatching itself or recursing into Scheduler/Executor.
class WasmFetchPending {
public:
    struct Entry {
        fl::shared_ptr<WasmFetchMailbox> mailbox;
        fl::task::Promise<Response> promise;
        fl::thread_id creator;
    };
    u32 store(const fl::shared_ptr<WasmFetchMailbox>& mailbox,
              fl::task::Promise<Response> promise) FL_NO_EXCEPT {
        fl::unique_lock<fl::mutex> lock(mMutex);
        do { ++mNext; } while (!mNext || mPending.find(mNext) != mPending.end());
        return mPending.try_set(mNext, Entry{mailbox, promise, fl::this_thread::get_id()}) ? mNext : 0;
    }
    fl::shared_ptr<WasmFetchMailbox> get(u32 id) FL_NO_EXCEPT {
        fl::unique_lock<fl::mutex> lock(mMutex);
        auto it = mPending.find(id);
        return it == mPending.end() ? fl::shared_ptr<WasmFetchMailbox>() : it->second.mailbox;
    }
    bool pump(bool owner, u32 now, bool all_creators = false) FL_NO_EXCEPT {
        if (!owner) return false;
        for (;;) {
            Entry entry;
            {
                fl::unique_lock<fl::mutex> lock(mMutex);
                auto it = mPending.begin();
                for (; it != mPending.end(); ++it) {
                    if ((all_creators || it->second.creator == fl::this_thread::get_id()) &&
                        it->second.mailbox->ready(now)) break;
                }
                if (it == mPending.end()) return false;
                entry = fl::move(it->second);
                mPending.erase(it);
            }
            entry.mailbox->deliver(entry.promise, now);
            // Return after each promise so its waiters can be notified before
            // another completion callback starts executing.
            return true;
        }
    }
private:
    fl::mutex mMutex;
    u32 mNext = 0;
    fl::flat_map<u32, Entry> mPending;
};

} } } } // namespace fl::net::http::detail
