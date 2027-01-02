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
| Red    | Any                | Network or HTTP error      |
| Yellow | JSON Promise       | Non-JSON response          |
| Orange | JSON Await         | Non-JSON response          |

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

The snippets use `https://`, which works in the WASM build. Native builds have no TLS, so change the URLs to `http://` there (see [Custom Headers](#custom-headers)).

Two WASM limits affect these snippets:

- A failed fetch resolves with a response whose status is 0. It does not reject,
  so `.catch_()` does not run. Check `response.ok()` as well.
- Every successful response is labelled `text/html`, so `is_json()` is false even
  for JSON, and approaches 3 and 4 skip their parsing. Parse `response.text()`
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
- ✅ Arduino `loop()` context (safe to block)

**⚠️ CRITICAL:** `await_top_level()` blocks execution - ONLY use in `loop()`, NEVER in callbacks!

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

Await pattern with JSON responses:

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

// With options (timeout, headers, etc.): native builds only, so http://
fl::net::http::FetchOptions opts("");
opts.timeout(5000).header("User-Agent", "FastLED");
fl::task::Promise<fl::net::http::Response> promise = fl::net::http::fetch_get("http://example.com", opts);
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
- `const T& value()` - Get success value (throws if error)
- `const string& error_message()` - Get error message

### fl::json

JSON object with safe access:

**Methods:**
- `Json operator[](key)` - Access nested value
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

Watch the serial output and LED colors to understand each approach!

## Platform Support

- ✅ **WASM** - Full networking via browser fetch API
- ✅ **POSIX** (Linux, macOS) - Native sockets
- ✅ **Windows** - Native sockets with fcntl emulation
- ⚠️ **ESP32** - Limited support (different networking API)
- ❌ **Arduino** - No networking (mock responses only)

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

fl::net::http::fetch_get("http://api.example.com/data", opts);
```

Custom headers work in native builds only: the WASM build fetches the URL with
the browser's defaults. `timeout()` has no effect in either build. Native
requests always allow 5 seconds to connect and 5 seconds between received data.

**Native builds have no TLS.** An `https://` URL is not rejected; the request is
sent unencrypted. Use `http://` URLs there, and send only test tokens: anyone on
the network path can read them.

### Multiple Parallel Requests

```cpp
// Start multiple requests (non-blocking)
fl::net::http::fetch_get("https://api1.com/data").then(handle_api1);
fl::net::http::fetch_get("https://api2.com/data").then(handle_api2);
fl::net::http::fetch_get("https://api3.com/data").then(handle_api3);

// All requests run in parallel!
```

## Troubleshooting

### WASM: "Network request failed"

**Cause:** CORS policy blocking request

**Solution:** Use CORS-enabled endpoints or run local test server:
```bash
uv run python examples/Asio/Client/test_server.py
```

### POSIX/Windows: "Connection refused"

**Cause:** Firewall or no internet connection

**Solutions:**
1. Check firewall settings
2. Use local test server (localhost bypasses firewall)
3. Try different URL

### "await_top_level blocked forever"

**Cause:** Used `await_top_level()` in callback context

**Solution:** Only use `await_top_level()` in `loop()`, use `.then()` in callbacks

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
