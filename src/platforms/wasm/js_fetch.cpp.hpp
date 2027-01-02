// UNITY_BUILD_EXCLUDE(compiled by fl/build/fl.net.http.fetch.cpp)
// IWYU pragma: private
#include "platforms/wasm/js_fetch.h"
#include "platforms/wasm/is_wasm.h"
#ifdef FL_IS_WASM
#include "platforms/wasm/js_fetch_state.h"
#include "fl/stl/singleton.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/unique_ptr.h"
#include "fl/stl/chrono.h"
#include "platforms/coroutine_runtime.h"
// IWYU pragma: begin_keep
#include <emscripten/proxying.h>
#include <emscripten/threading.h>
#include <emscripten.h>
// IWYU pragma: end_keep

extern "C" void js_fetch_async(fl::u32 id, const char* url, const char* method,
    const char* headers, const char* body, fl::u32 size, int timeout,
    fl::u32 body_limit, fl::u32 header_limit);

namespace fl {
using net::http::detail::WasmFetchMailbox;
using net::http::detail::WasmFetchInput;
using net::http::detail::FetchWorker;

// Only the creating thread delivers a request. No scheduler or promise state
// is touched by the helper, and every entry is removed before invoking user code.
static net::http::detail::WasmFetchPending& pending_fetches() {
    return fl::Singleton<net::http::detail::WasmFetchPending>::instance();
}
void wasm_fetch_await_pump() FL_NO_EXCEPT {
    // A first request from a coroutine queues helper creation here. A top-level
    // await may be pumping coroutines without returning to the JS event loop.
    if (emscripten_is_main_runtime_thread())
        emscripten_proxy_execute_queue(emscripten_proxy_get_system_queue());
    // The cooperative runner parks the sketch thread while a coroutine runs.
    // Thus sketch delivery cannot race coroutine delivery. Other pthreads
    // may only drain their own requests; no Scheduler/Executor is entered.
    while (pending_fetches().pump(true, fl::millis(), emscripten_is_main_runtime_thread()))
        fl::platforms::ICoroutineRuntime::instance().wakeWaiters();
}
extern "C" void js_fetch_success_callback(u32 id, int status, const char* text,
    u32 text_size, const char* headers, u32 header_size, const char* body, u32 size) {
    auto state = pending_fetches().get(id);
    if (state) state->success(status, fl::string_view(text, text_size),
        fl::string_view(headers, header_size), fl::span<const char>(body, size));
    fl::platforms::ICoroutineRuntime::instance().wakeWaiters();
}
extern "C" void js_fetch_error_callback(u32 id, int code) {
    auto state = pending_fetches().get(id);
    const char* error = code == 2 ? "Request timeout" :
        code == 3 ? "Response exceeds browser body (16 MiB) or metadata (16 KiB) limit" :
        code == 4 ? "Response allocation failed" : "Browser network, CORS or redirect error";
    if (state) state->failure(error);
    fl::platforms::ICoroutineRuntime::instance().wakeWaiters();
}

struct WasmFetchDispatch {
    u32 id;
    fl::string url, method, headers, body;
    int timeout;
};
static void dispatch_fetch(void* opaque) {
    fl::unique_ptr<WasmFetchDispatch> request(static_cast<WasmFetchDispatch*>(opaque));
    js_fetch_async(request->id, request->url.c_str(), request->method.c_str(),
        request->headers.c_str(), request->body.c_str(), request->body.size(),
        request->timeout, net::http::detail::kWasmFetchBodyLimit, FetchWorker::kHeaderLimit);
}
static void* fetch_helper_main(void*) {
    // The pthread must keep servicing its own JS event loop after this returns
    // to Emscripten; no join or synchronous proxy depends on the sketch thread.
    emscripten_exit_with_live_runtime();
    return nullptr;
}
class WasmFetchHelper {
public:
    bool submit(WasmFetchDispatch* request) {
        fl::unique_lock<fl::mutex> lock(mMutex);
        if (!mQueue) {
            // pthread_create itself proxies worker allocation to the runtime
            // thread. A coroutine must enqueue bootstrap and yield, never
            // wait synchronously while that thread is waiting for its baton.
            if (pthread_self() != emscripten_main_runtime_thread_id()) {
                return emscripten_proxy_async(emscripten_proxy_get_system_queue(),
                    emscripten_main_runtime_thread_id(), bootstrap, request);
            }
            mQueue = em_proxying_queue_create();
            if (!mQueue) return false;
            if (pthread_create(&mThread, nullptr, fetch_helper_main, nullptr)) {
                em_proxying_queue_destroy(mQueue);
                mQueue = nullptr;
                return false;
            }
        }
        return emscripten_proxy_async(mQueue, mThread, dispatch_fetch, request);
    }
private:
    static void bootstrap(void* opaque) {
        auto* request = static_cast<WasmFetchDispatch*>(opaque);
        if (!fl::Singleton<WasmFetchHelper>::instance().submit(request)) {
            auto state = pending_fetches().get(request->id);
            if (state) state->failure("Browser fetch helper unavailable (pthread pool exhausted)");
            delete request; // ok bare allocation: asynchronous dispatch owns this request
            fl::platforms::ICoroutineRuntime::instance().wakeWaiters();
        }
    }
    fl::mutex mMutex;
    em_proxying_queue* mQueue = nullptr; // Opaque runtime resource, process lifetime.
    pthread_t mThread{};
};

fl::task::Promise<net::http::Response> wasm_fetch_request(
    const fl::string& url, const net::http::RequestOptions& options) FL_NO_EXCEPT {
    auto promise = fl::task::Promise<net::http::Response>::create();
    WasmFetchInput input(url, options);
    if (input.error) { promise.complete_with_error(fl::task::Error(input.error)); return promise; }
    auto mailbox = fl::make_shared<WasmFetchMailbox>(fl::millis(), options.timeout_ms);
    if (!mailbox) { promise.complete_with_error(fl::task::Error("Request allocation failed")); return promise; }
    u32 id = pending_fetches().store(mailbox, promise);
    if (!id) { promise.complete_with_error(fl::task::Error("Request callback allocation failed")); return promise; }
    auto request = fl::make_unique<WasmFetchDispatch>();
    if (request) {
        request->id = id;
        request->url = fl::move(input.url);
        request->headers = fl::move(input.headers);
        request->method = options.method;
        request->body = options.body;
        request->timeout = options.timeout_ms;
    }
    if (!request || request->method.size() != options.method.size() ||
        request->body.size() != options.body.size()) mailbox->failure("Request allocation failed");
    else if (fl::Singleton<WasmFetchHelper>::instance().submit(request.get())) request.release();
    else mailbox->failure("Browser fetch helper unavailable (pthread pool exhausted)");
    return promise;
}
void WasmFetchRequest::response(const FetchResponseCallback& callback) FL_NO_EXCEPT {
    net::http::fetch(mUrl, callback);
}
// FL_LINT_ALLOW_GLOBAL(Stateless compatibility facade; no registration or allocation.)
WasmFetch wasm_fetch;
} // namespace fl
#endif // FL_IS_WASM
