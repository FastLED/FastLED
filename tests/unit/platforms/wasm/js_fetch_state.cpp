#include "test.h"
#include "platforms/wasm/js_fetch_state.h"
#include "fl/stl/malloc.h"
#include "fl/task/task.h"
#include "fl/task/executor.h"

FL_TEST_FILE(FL_FILEPATH) {
namespace {
using namespace fl::net::http;
using namespace fl::net::http::detail;

FL_TEST_CASE("WASM prepares shared request rules and preserves binary bodies") {
    RequestOptions opts("POST");
    opts.headers["Host"] = "ignored";
    opts.headers["X-Test"] = "kept";
    opts.body = fl::string("a\0b", 3);
    WasmFetchInput input("example.com/path?q=1#fragment", opts);
    FL_CHECK_TRUE(input.error == nullptr);
    FL_CHECK_EQ(input.url, "https://example.com/path?q=1");
    FL_CHECK_EQ(input.headers, "X-Test\nkept\n");
    FL_CHECK_EQ(opts.body.size(), 3);
    FL_CHECK_TRUE(WasmFetchInput("ftp://example.com/", opts).error != nullptr);
    FL_CHECK_TRUE(WasmFetchInput("http://example.com/", opts).error == nullptr);
    opts.headers["X-Test"] = fl::string("bad\0value", 9);
    FL_CHECK_TRUE(WasmFetchInput("example.com", opts).error != nullptr);
    opts.headers.clear();
    opts.method = "GET\r\n";
    FL_CHECK_TRUE(WasmFetchInput("example.com", opts).error != nullptr);
}

FL_TEST_CASE("WASM mailbox completes on drain exactly once with real metadata") {
    WasmFetchMailbox mailbox(10, 5000);
    auto promise = fl::task::Promise<Response>::create();
    const char bytes[] = {'A', 0, 'B'};
    mailbox.success(404, "Not Here", "content-type\napplication/octet-stream\nx-test\nyes\n", bytes);
    FL_CHECK_FALSE(promise.is_completed());
    FL_CHECK_TRUE(mailbox.deliver(promise, 11));
    FL_CHECK_TRUE(promise.is_resolved());
    FL_CHECK_EQ(promise.value().status(), 404);
    FL_CHECK_EQ(promise.value().status_text(), "Not Here");
    FL_CHECK_EQ(promise.value().text().size(), 3);
    FL_CHECK_EQ(promise.value().text()[1], '\0');
    FL_CHECK_EQ(promise.value().get_header("x-test").value(), "yes");
    mailbox.failure("late");
    FL_CHECK_EQ(promise.value().status(), 404);
}

FL_TEST_CASE("WASM mailbox rejects network errors timeouts and oversized bodies") {
    auto promise = fl::task::Promise<Response>::create();
    WasmFetchMailbox timed(0xfffffffe, 5);
    FL_CHECK_FALSE(timed.deliver(promise, 1));
    FL_CHECK_TRUE(timed.deliver(promise, 3));
    FL_CHECK_TRUE(promise.is_rejected());
    timed.success(200, "OK", "", {});
    FL_CHECK_EQ(promise.error().message, "Request timeout");
    WasmFetchMailbox failed(0, 0);
    promise = fl::task::Promise<Response>::create();
    failed.failure("Network error");
    FL_CHECK_TRUE(failed.deliver(promise, 1));
    FL_CHECK_TRUE(promise.is_rejected());
    WasmFetchMailbox large(0, 5000, 1024);
    fl::string body;
    body.resize(1025, 'a');
    promise = fl::task::Promise<Response>::create();
    large.success(200, "OK", "", body);
    FL_CHECK_TRUE(large.deliver(promise, 1));
    FL_CHECK_TRUE(promise.is_rejected());
}

FL_TEST_CASE("WASM mailbox accepts limit and rejects zero status and malformed metadata") {
    fl::string body(1024 * 1024, 'a');
    WasmFetchMailbox full(0, 5000);
    auto promise = fl::task::Promise<Response>::create();
    full.success(500, "Server Error", "", body);
    FL_CHECK_TRUE(full.deliver(promise, 1));
    FL_CHECK_TRUE(promise.is_resolved());
    FL_CHECK_EQ(promise.value().text(), body);
    for (int status : {0, 200}) {
        WasmFetchMailbox bad(0, 5000);
        promise = fl::task::Promise<Response>::create();
        bad.success(status, "", "unterminated", {});
        FL_CHECK_TRUE(bad.deliver(promise, 1));
        FL_CHECK_TRUE(promise.is_rejected());
    }
    WasmFetchMailbox defaults(0, 0);
    promise = fl::task::Promise<Response>::create();
    FL_CHECK_FALSE(defaults.deliver(promise, 4999));
    FL_CHECK_TRUE(defaults.deliver(promise, 5000));
    FL_CHECK_TRUE(promise.is_rejected());
}

FL_TEST_CASE("WASM mailbox rejects allocation refusal rather than truncated success") {
    fl::string body(4096, 'a');
    WasmFetchMailbox mailbox(0, 5000);
    auto promise = fl::task::Promise<Response>::create();
    fl::libc_impl::set_malloc_hook([](size_t) { return false; });
    mailbox.success(200, "OK", "", body);
    fl::libc_impl::set_malloc_hook(nullptr);
    FL_CHECK_TRUE(mailbox.deliver(promise, 1));
    FL_CHECK_TRUE(promise.is_rejected());
}

FL_TEST_CASE("WASM only the sketch owner drains and callbacks may await reentrantly") {
    WasmFetchPending pending;
    auto first = fl::task::Promise<Response>::create();
    auto second = fl::task::Promise<Response>::create();
    auto a = fl::make_shared<WasmFetchMailbox>(0, 5000);
    auto b = fl::make_shared<WasmFetchMailbox>(0, 5000);
    auto aid = pending.store(a, first);
    pending.store(b, second);
    a->success(200, "OK", "", {});
    b->success(404, "Missing", "", {});
    FL_CHECK_FALSE(pending.pump(false, 1));
    FL_CHECK_FALSE(first.is_completed());
    FL_CHECK_FALSE(second.is_completed());
    first.then([&](const Response&) {
        FL_CHECK_FALSE(static_cast<bool>(pending.get(aid)));
        FL_CHECK_TRUE(pending.pump(true, 1));
        FL_CHECK_TRUE(second.is_completed());
    });
    FL_CHECK_TRUE(pending.pump(true, 1));
    FL_CHECK_TRUE(first.is_resolved());
    FL_CHECK_TRUE(second.is_resolved());
    FL_CHECK_FALSE(pending.pump(true, 1));
}

FL_TEST_CASE("WASM owner identity excludes another pthread and pump does not rerun a task") {
    WasmFetchOwner owner;
    FL_CHECK_FALSE(owner.is_owner());
    owner.bind();
    FL_CHECK_TRUE(owner.is_owner());
    bool foreign_owner = true;
    fl::thread other([&] { owner.bind(); foreign_owner = owner.is_owner(); });
    other.join();
    FL_CHECK_FALSE(foreign_owner);
    WasmFetchPending pending;
    auto promise = fl::task::Promise<Response>::create();
    auto mailbox = fl::make_shared<WasmFetchMailbox>(0, 5000);
    pending.store(mailbox, promise);
    mailbox->success(200, "OK", "", {});
    int calls = 0;
    auto task = fl::task::every_ms(0).then([&] {
        ++calls;
        pending.pump(owner.is_owner(), 1);
        FL_CHECK_TRUE(promise.is_resolved());
    });
    fl::task::Scheduler::instance().add_task(task);
    fl::task::Scheduler::instance().update();
    task.cancel();
    fl::task::Scheduler::instance().update();
    FL_CHECK_EQ(calls, 1);
}
FL_TEST_CASE("WASM a foreign await cannot consume another thread's request") {
    WasmFetchPending pending;
    auto promise = fl::task::Promise<Response>::create();
    auto mailbox = fl::make_shared<WasmFetchMailbox>(0, 5000);
    pending.store(mailbox, promise);
    mailbox->success(200, "OK", "", {});
    bool drained = true;
    fl::thread other([&] { drained = pending.pump(true, 1); });
    other.join();
    FL_CHECK_FALSE(drained);
    FL_CHECK_FALSE(promise.is_completed());
    FL_CHECK_TRUE(pending.pump(true, 1));
    FL_CHECK_TRUE(promise.is_resolved());
}
} // namespace
} // FL_TEST_FILE
