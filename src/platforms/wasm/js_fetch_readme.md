# Browser HTTP fetch

Use `fl/net/http/fetch.h` and pump `fl::task::run()` in the sketch loop.
`fetch_get`, `fetch_post`, other method helpers, and `FetchOptions` use the
browser's native Fetch API. The compatibility facade
`fl::wasm_fetch.get(url).response(callback)` uses the same path.

Requests reuse `FetchUrl`, `valid_request` and `reserved_header` from
`fetch_rules.h`. A scheme-less address means **https://**, never a URL relative
to the page. Only HTTP and HTTPS are allowed. Explicit HTTP is permitted subject
to the browser's mixed-content policy. HTTPS never falls back to HTTP.
CR, LF and NUL in URLs, methods or header fields are rejected before dispatch;
request and response bodies preserve arbitrary bytes, including NUL.

Methods, caller headers and binary request bodies are forwarded. Browser Fetch
rejects unsupported methods and GET/HEAD bodies. Host, Connection,
Content-Length and Transfer-Encoding are omitted using the shared reserved
header rule. Browsers additionally control forbidden request headers such as
Cookie, Origin, Referer, Accept-Encoding, Access-Control-Request-*, Sec-*,
Proxy-*, Date, Expect, Trailer, Upgrade and Via; these may be dropped or refused.
User-Agent handling varies by browser. Do not depend on overriding a browser
controlled header. Browser cookies/credentials follow Fetch's default
same-origin credential policy, and CORS/preflight rules still apply.

HTTP errors are responses: 404 and 500 resolve with the real status, status
text, browser-visible headers and binary body. Status text can be empty (for
example with HTTP/2). Headers use browser-normalized lowercase names and
combined values. CORS hides unexposed response headers, and Set-Cookie is never
exposed to JavaScript. This API cannot recover metadata hidden by the browser.
Transport, CORS, redirect, timeout, allocation and size errors **reject** the
promise. The callback API matches desktop: it calls back once with a synthetic
500 Internal Server Error response whose body describes the failure.
Diagnostics contain fixed descriptions, never URLs, headers or body data.

## Redirect policy

Desktop can return an unfollowed 3xx response. Browsers cannot reliably expose
one: `redirect: 'manual'` produces an opaque redirect with status zero.
This bridge uses **`redirect: 'error'`** and rejects all redirects, including
same-origin and HTTPS-to-HTTPS redirects. It never follows an HTTPS-to-HTTP
redirect, even if an intermediate hop would have returned to HTTPS. This is a
conservative browser limitation, not full desktop redirect parity. Opaque and
opaque-redirect responses are explicitly rejected, never empty successes.

## Deadlines, memory and threading

The whole-request timeout defaults to **5000 ms** (also for nonpositive timeout
values). An AbortController deadline includes receiving the entire body. The
JS timer is cleared on success, failure, abort and allocation failure. C++ also
checks the elapsed deadline on the pumping thread, including dispatch delay.
The fetch helper's event loop runs independently of a blocked sketch thread.

The browser-specific `kWasmFetchBodyLimit` is **16 MiB decoded response body**.
Header limits come from `FetchWorker`: **16 KiB
response header wire representation**, and **16 KiB status text**. Request
header wire representation is also limited to 16 KiB. A 1 MiB body is accepted.
The stream is bounded as chunks arrive; it is never read with an unbounded
`text()` or `arrayBuffer()`. Content-Length is not used to validate decoded
bytes, since browsers decompress responses and can hide framing headers.
Each response buffer crossing into WASM uses malloc/free, with allocation
failure reported without allocating an error string.
WASM uses a fixed 250 MiB heap with growth disabled and links with
`ABORTING_MALLOC=0` so allocator refusal returns null instead of terminating
the module. When memory growth is enabled Emscripten already defaults to
non-aborting malloc, so the explicit setting is redundant in that configuration.
Body lengths are explicit; no strlen or asynchronous stack-string allocations
are used. Transient JS chunk
storage plus the transfer buffer and C++ mailbox can coexist within these
limits (a browser stream may itself yield a larger chunk before rejection).

The first request lazily creates one helper pthread. An owned request copies
the URL, method, headers and body before `emscripten_proxy_async` hands it to
that thread. `js_fetch_async` has no main-thread proxy: Fetch and its callbacks
run on the helper's event loop, kept alive with
`emscripten_exit_with_live_runtime`. Coroutine-first bootstrap is itself queued
asynchronously to the runtime thread, so creating the helper never blocks the
coroutine waiting for the sketch thread. Failure to create or enqueue work
rejects cleanly. Four workers are prewarmed, but the pool can grow. The helper
uses one worker after the first fetch. Three coroutine workers can then start
without growing the pool. More coroutines start on a later event-loop turn.
The runner skips workers that have not started instead of handing them the
baton and blocking startup. If an await blocks the sketch before a new helper
worker can start, its request times out cleanly. Destroying an unstarted coroutine
detaches its worker and transfers context ownership under its mutex. When that
worker starts, it observes the exit signal, skips user code and deletes its
context. No join or timer waits for startup. If the event loop never resumes,
the worker cannot start and that retained context cannot be reclaimed.

`main()` returns immediately; it is not proxied to another pthread. The real
frontend already drives setup/loop on its own Web Worker. Proxying the dummy
main created a second runtime identity and an exit message racing setup await.
The frontend worker can safely park on Atomics while the helper services Fetch.

Helper callbacks copy results into mutex-protected mailboxes and wake waiters;
they never complete promises or invoke user callbacks. The sketch pump can
deliver any ready request, including an asynchronous request whose coroutine
has returned. A coroutine awaiting its own request can drain that request's
creator-thread entries without entering Scheduler or Executor. The cooperative
runner parks the sketch thread while a coroutine runs, so these delivery paths
cannot concurrently access Promise state. Registry removal under its mutex
selects exactly one delivery before invoking callbacks. Delivery also wakes
waiters after completing the promise. Mailboxes ignore duplicate publications;
late callbacks after registry removal are harmless.

`fl::task::await`, including nested task callbacks, only drains fetch mailboxes.
The platform runtime pump also drains them for `await_top_level`. Neither hook
recursively runs the scheduler. Promises transferred to arbitrary independent
pthread consumers need caller synchronization; the Promise API's callback
registration/update methods are not a general concurrent-consumer interface.

The weak hooks have no storage or registration in no-fetch sketches. The bridge
is isolated with the existing standalone fetch translation unit, so Blink does
not retain helper, registry, thread-identity or network code. Linker glue and
export/import caches are per sketch: a fetching sketch's cached roots must not
be reused for Blink.

## Why a helper thread

The helper pthread lets setup, loop, coroutine await and await_top_level wait
while Fetch runs. It costs one worker only after the first request. The sketch
thread keeps sole ownership of Scheduler and Executor. Promise delivery follows
the cooperative ownership rules above.

Fetch on the browser main thread would need a second message protocol in every
host page because the module does not run there. It would also run on the UI
thread.

Running setup and loop on a pthread would free the event loop for all async
browser work. But the frontend calls extern_loop, pushAudioSamples,
processUiInput and getFrameData synchronously on one thread. Each call would
need a handshake or locks. postMessage in js_library would change owner too.

Coroutine await must yield. The wrapping clock now makes that yield return
within the runner's time budget. Yielding alone cannot help setup, loop or
await_top_level because those calls do not return to the event loop.

## Regression tests

`bash test platforms_wasm_js_fetch_state` tests shared preparation and mailbox delivery
on the host. `PYTEST_ADDOPTS='-k test_wasm_fetch_library' bash test --py --verbose`
runs the production JS library in Node against a local server, with an emulated
Emscripten heap/ABI. It does not establish browser CORS or pthread integration.
`bash compile wasm --examples Blink` checks the actual WASM build and its
unused-fetch footprint.

These tests do not start a browser. A browser check must load `fastled.js` in a
Web Worker, as the frontend does, and pass `mainScriptUrlOrBlob` with the address
of `fastled.js`. Without it, each pthread worker loads the host script and
starts a second copy of the sketch, which makes the results meaningless.
