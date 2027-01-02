# Client.ino - HTTP Client Tutorial

Educational tutorial for FastLED's HTTP fetch API (`fl::net::http`) with explicit types for learning.

## Overview

This comprehensive tutorial demonstrates **4 different async approaches** for HTTP networking in FastLED:

1. **Promise-based** - JavaScript-like `.then()` and `.catch_()` callbacks
2. **Await-based** - Synchronous-style `fl::task::await_top_level()` pattern
3. **JSON Promise** - Promise pattern with automatic JSON parsing
4. **JSON Await** - Await pattern with JSON response handling

The example **cycles through all 4 approaches** every 10 seconds with LED feedback to help you understand different async patterns.

## Educational Focus

**All types are explicitly declared** (no `auto`) to help you understand FastLED's async type system:

- `fl::task::Promise<T>` - Represents a future value
- `fl::task::PromiseResult<T>` - Wraps success value or error
- `fl::net::http::Response` - HTTP response with status/headers/body
- `fl::optional<T>` - May or may not contain a value
- `fl::task::Error` - Error information
- `fl::json` - JSON parsing with safe access

## LED Status Indicators

| Color  | Approach           | Meaning                    |
|--------|--------------------|----------------------------|
| Green  | Promise-based      | HTTP success (.then)       |
| Blue   | Await-based        | HTTP success (await)       |
| Blue   | JSON Promise       | JSON parsed (promise)      |
| Cyan   | JSON Await         | JSON parsed (await)        |
| Orange | Promise-based      | HTTP error                 |
| Yellow | JSON Promise       | Non-JSON response          |
| Orange | JSON Await         | Non-JSON response          |
| Red    | JSON Promise       | HTTP error                 |
| Purple | JSON Promise       | Network error              |
| Red    | All others         | Network error              |

The await approaches do not check the HTTP status, so a 404 also shows blue, cyan or orange.

## Usage

### 1. Compile the Tutorial

Snippets in this file need `#include "fl/net/http/fetch.h"` and `#include "fl/task/executor.h"`. `Client.ino` currently carries a `// @filter: (platform is nonexistent_disable)` line, so example sweeps skip it; an explicit `bash compile wasm` prints a filter warning and builds it anyway.

```bash
# For WASM (recommended - full networking)
bash compile wasm --examples Client

# Host build of the companion test suite
bash test --examples ClientValidation --full
```

### 2. Run the Tutorial

**WASM (browser):**
```bash
bash run wasm Client
```

### 3. With Local Test Server (Optional)

For testing without internet connection:

```bash
# Terminal 1: Start local test server
uv run python examples/Asio/Client/test_server.py

# Terminal 2: Modify tutorial to use localhost:8081
# (Edit ClientReal.h to change URLs from fastled.io/httpbin.org to localhost:8081)
```

## Async Approaches Explained

The snippets use `https://`. In the browser, the browser handles TLS. Native builds on Linux and macOS need the OpenSSL runtime and trusted CA certificates (see [HTTPS in Native Builds](#https-in-native-builds)). See [Platform Support](#platform-support) for the rest.

In native builds, results arrive when the task scheduler runs. Call `fl::task::run()` in `loop()` to drive it.

Three WASM limits affect these snippets:

- **Await does not work in the browser yet.** `fl::task::await()` and
  `await_top_level()` block the thread that would receive the reply. They return
  a timeout error after about 10 seconds. Use `.then()` (approaches 1 and 3).
- A failed fetch resolves with a response whose status is 0. It does not reject,
  so `.catch_()` does not run. This includes HTTP errors such as 404. Check
  `response.ok()` as well.
- Every successful response is labelled `text/html`, so `is_json()` is false even
  for JSON, and approach 3 skips its parsing. Parse `response.text()`
  with `fl::json::parse()` there instead.

### APPROACH 1: Promise-based (.then/.catch)

JavaScript-like async pattern with method chaining:

```cpp
fl::task::Promise<fl::net::http::Response> promise = fl::net::http::fetch_get("https://fastled.io");
promise.then([](const fl::net::http::Response& response) {
    if (response.ok()) {
        FL_WARN("Success: " << response.text());
    } else {
        FL_WARN("Failed: " << response.status() << " " << response.text());
    }
}).catch_([](const fl::task::Error& error) {
    FL_WARN("Error: " << error.message);
});
```

**When to use:**
- ✅ Non-blocking UI/LED updates during request
- ✅ Multiple parallel requests
- ✅ Event-driven architectures

### APPROACH 2: Await-based (fl::task::await_top_level)

Synchronous-style code that blocks until completion:

```cpp
fl::task::Promise<fl::net::http::Response> promise = fl::net::http::fetch_get("https://fastled.io");
fl::task::PromiseResult<fl::net::http::Response> result = fl::task::await_top_level(promise);

if (result.ok() && result.value().ok()) {
    FL_WARN("Success: " << result.value().text());
} else if (result.ok()) {
    FL_WARN("Failed: " << result.value().status() << " " << result.value().text());
} else {
    FL_WARN("Error: " << result.error_message());
}
```

**When to use:**
- ✅ Simple request/response patterns
- ✅ Traditional imperative code style
- ✅ Native builds, in `loop()` (not in the browser yet)

**⚠️ CRITICAL:** `await_top_level()` blocks execution - ONLY use in `loop()`, NEVER in callbacks! It gives up after roughly 10 seconds, even if `timeout()` is longer.

### APPROACH 3: JSON Promise

Promise pattern with automatic JSON parsing:

```cpp
fl::net::http::fetch_get("https://httpbin.org/json").then([](const fl::net::http::Response& response) {
    if (response.is_json()) {
        fl::json data = response.json();
        fl::string author = data["slideshow"]["author"] | fl::string("unknown");
        FL_WARN("Author: " << author);
    }
}).catch_([](const fl::task::Error& error) {
    FL_WARN("Error: " << error.message);
});
```

**Features:**
- Automatic Content-Type detection
- Safe access with default values (`|` operator)
- Nested object/array access
- No manual parsing needed

### APPROACH 4: JSON Await

Await pattern with JSON responses (native builds only for now):

```cpp
fl::task::Promise<fl::net::http::Response> promise = fl::net::http::fetch_get("https://httpbin.org/get");
fl::task::PromiseResult<fl::net::http::Response> result = fl::task::await_top_level(promise);

if (result.ok() && result.value().is_json()) {
    fl::json data = result.value().json();
    fl::string origin = data["origin"] | fl::string("unknown");
    FL_WARN("Origin: " << origin);
}
```

**Combines:**
- Synchronous-style code (await)
- Automatic JSON parsing
- Safe nested access

## API Reference

### fl::net::http::fetch_get(url, options)

Make HTTP GET request:

```cpp
// Simple GET
fl::task::Promise<fl::net::http::Response> promise = fl::net::http::fetch_get("https://example.com");

// With options (timeout, headers, etc.): the WASM build ignores them
fl::net::http::FetchOptions opts("");
opts.timeout(5000).header("User-Agent", "FastLED");
fl::task::Promise<fl::net::http::Response> with_options = fl::net::http::fetch_get("https://example.com", opts);
```

### fl::net::http::Response

HTTP response object:

**Methods:**
- `int status()` - HTTP status code (200, 404, etc.)
- `const string& status_text()` - Status text ("OK", "Not Found")
- `bool ok()` - True if status 200-299
- `const string& text()` - Response body as string
- `fl::json json()` - Parse response as JSON (cached)
- `bool is_json()` - Check if response is JSON
- `optional<string> get_content_type()` - Get Content-Type header

### fl::task::Promise<T>

Represents future value:

**Methods:**
- `Promise& then(callback)` - Success handler
- `Promise& catch_(callback)` - Error handler

### fl::task::PromiseResult<T>

Wraps success or error:

**Methods:**
- `bool ok()` - Check if successful
- `const T& value()` - Get success value (check `ok()` first: after an error this is a default `T`, and a default `Response` has status 200)
- `string error_message()` - Get error message

### fl::json

JSON object with safe access:

**Methods:**
- `json operator[](key)` - Access nested value
- `T operator|(default)` - Get value or default
- `bool contains(key)` - Check if key exists
- `bool is_array()` - Check if JSON array
- `size_t size()` - Array/object size

## Tutorial Behavior

The example **automatically cycles** through all 4 approaches:

```
0-10s:  Approach 1 (Promise)        → Green LEDs on success
10-20s: Approach 2 (Await)          → Blue LEDs on success
20-30s: Approach 3 (JSON Promise)   → Blue LEDs on success
30-40s: Approach 4 (JSON Await)     → Cyan LEDs on success
40s+:   Repeats from Approach 1
```

These are the results of a native run. In the browser, approaches 2 and 4 freeze the sketch for about 10 seconds and then show red, and approach 3 shows yellow (see the WASM limits above).

Watch the serial output and LED colors to understand each approach!

## Platform Support

- ✅ **WASM** - HTTP and HTTPS GET through the browser's fetch API, without custom headers, methods or bodies
- ✅ **Linux, macOS** (native builds) - HTTP, and HTTPS through OpenSSL. HTTPS on macOS has not been tested.
- ⚠️ **Windows** (native builds) - HTTP only. HTTPS requests fail with an error.
- ❌ **ESP32, Arduino and other boards** - No fetch. Every request returns status 501 (Not Implemented).

## Common Patterns

### Error Handling

**Promise-based:**
```cpp
fl::net::http::fetch_get(url).then([](const fl::net::http::Response& r) {
    if (!r.ok()) {
        FL_WARN("HTTP error: " << r.status());
    }
}).catch_([](const fl::task::Error& e) {
    FL_WARN("Network error: " << e.message);
});
```

**Await-based:**
```cpp
fl::task::PromiseResult<fl::net::http::Response> result = fl::task::await_top_level(fl::net::http::fetch_get(url));
if (!result.ok()) {
    FL_WARN("Request failed: " << result.error_message());
}
```

### Custom Headers

```cpp
fl::net::http::FetchOptions opts("");
opts.header("Authorization", "Bearer test-token")
    .header("X-Custom", "value");

fl::net::http::fetch_get("https://api.example.com/data", opts);
```

Custom headers and `timeout()` work in native builds only. The WASM build fetches
the URL with the browser's defaults. `Host`, `Connection`, `Content-Length` and
`Transfer-Encoding` are set for you, and your values for them are dropped.

`timeout()` covers the whole native request: DNS, connecting, TLS and reading the
response. The default is 5 seconds.

### HTTPS in Native Builds

- **The server is always verified.** TLS 1.2 or newer is required. The certificate
  chain and the host name or IP address are checked. There is no option to skip this.
- **HTTPS never falls back to HTTP.** A URL with no scheme uses HTTPS. Write
  `http://` for a local device without TLS. Anyone on the network path can read
  an `http://` request, so do not send secrets that way.
- **Redirects are not followed.** You get the 3xx response.

OpenSSL is loaded by the first HTTPS request. There is nothing to link. Install
OpenSSL and the CA certificates with your system's package manager:

- **Linux:** `libssl.so.3` or `libssl.so.1.1`. On NixOS you may need to add
  the OpenSSL `lib` directory to `LD_LIBRARY_PATH`.
- **macOS:** OpenSSL 3 from Homebrew or MacPorts.
- **Windows:** not supported yet.

### Multiple Parallel Requests

```cpp
// Start multiple requests (non-blocking)
fl::net::http::fetch_get("https://api1.com/data").then(handle_api1);
fl::net::http::fetch_get("https://api2.com/data").then(handle_api2);
fl::net::http::fetch_get("https://api3.com/data").then(handle_api3);

// All requests run in parallel!
```

## Troubleshooting

### WASM: status 0 and "Fetch Error: ..."

**Cause:** Often the server does not allow cross-origin requests (CORS). It can also be an HTTP error such as 404, or no connection.

**Solution:** Read the message in `response.text()`. Use CORS-enabled endpoints, or the `/json` and `/get` endpoints of the local test server:
```bash
uv run python examples/Asio/Client/test_server.py
```

### Native: "Connection failed", "DNS lookup failed" or "Request timeout"

**Cause:** Firewall, no internet connection, or a server that is down or slow

**Solutions:**
1. Check firewall settings
2. Use local test server (localhost bypasses firewall)
3. Try different URL
4. Raise `timeout()` for a slow server

### Native: errors that start with "HTTPS"

| Message | Meaning |
|---------|---------|
| `HTTPS needs OpenSSL, which was not found or lacks required symbols` | Install OpenSSL. On Windows, HTTPS is not supported yet. |
| `HTTPS certificate untrusted or CA store unavailable` | The CA certificates are missing, or none of them signed the server's certificate. |
| `HTTPS certificate expired` | The server's certificate is out of date, or your computer's clock is wrong. |
| `HTTPS host mismatch` | The certificate is for a different host name. |

### "await_top_level timeout - promise did not complete"

**Cause:** `await_top_level()` ran in the browser or inside a callback, or the request took too long

**Solution:** Use `.then()` in the browser and in callbacks. Use `await_top_level()` only in `loop()` of a native build.

## Next Steps

- **Validation Testing**: See `ClientValidation.ino` for automated test suite
- **Server Tutorial**: See `Server.ino` for HTTP server example
- **Advanced**: Combine fetch with LED effects (e.g., weather-reactive LEDs)
- **Production**: Add retry logic, caching, rate limiting

## See Also

- **ClientValidation.ino** - Automated test suite for fetch API
- **Server.ino** - HTTP server tutorial
- **src/fl/net/http/fetch.h** - Fetch API source code
- **agents/docs/cpp-standards.md** - C++ coding standards
