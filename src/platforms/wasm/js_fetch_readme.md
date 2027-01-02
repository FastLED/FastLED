# FastLED WASM JavaScript Fetch API

## Overview

This module provides a simple, fluent HTTP fetch API for FastLED WASM applications using **native JavaScript fetch()** with async callbacks to C++. The implementation allows JavaScript to handle HTTP requests and call back into async C++ functions when responses arrive.

## Features

- **Cross-Platform API**: `fl/net/http/fetch.h` works on WASM and other platforms
- **Simple Function Interface**: `fl::net::http::fetch(url, callback)`
- **Fluent API**: `fl::wasm_fetch.get(url).response(callback)` for WASM builds
- **Concurrent Requests**: Full support for multiple simultaneous HTTP requests (WASM only)
- **Thread Safety**: Uses mutex-protected request ID system for safe concurrent access
- **JavaScript Native**: Uses browser's native `fetch()` for maximum compatibility
- **Async Callbacks**: JavaScript can call back into C++ async functions
- **Error Handling**: Comprehensive error reporting for network and HTTP errors
- **CORS Support**: Works with CORS-enabled endpoints
- **Memory Safe**: Automatic cleanup of callbacks and resources with no race conditions

## Usage

### Cross-Platform API (Recommended)

Use `https://` in WASM builds. The browser handles TLS, and it blocks `http://`
requests from a page that was itself loaded over HTTPS. Native builds have no TLS
and send plain HTTP even for an `https://` URL, so use an `http://` endpoint there.

```cpp
#include "FastLED.h"
#include "fl/net/http/fetch.h"

#ifdef FL_IS_WASM
const char* const URL = "https://httpbin.org/json";
#else
const char* const URL = "http://httpbin.org/json";  // native fetch has no TLS
#endif

void setup() {
    fl::net::http::fetch(URL, [](const fl::net::http::Response& resp) {
        if (resp.ok()) {
            FL_WARN("Success: " << resp.text());
        } else {
            FL_WARN("Error: " << resp.text());
        }
    });
}

void loop() {
    fl::task::run();  // native builds pump the request from the task scheduler
    // On WASM, responses arrive asynchronously via JavaScript.
    // On platforms without networking, the callback gets an immediate error response.
}
```

### WASM-Specific API (Advanced)

```cpp
#include "FastLED.h"
#include "fl/net/http/fetch.h"
#include "platforms/wasm/js_fetch.h"  // WASM only

void setup() {
    fl::wasm_fetch.get("https://httpbin.org/json")
        .response([](const fl::net::http::Response& resp) {
            FL_WARN("Response received: " << resp.text());
        });
}
```

### Concurrent Requests

```cpp
void setup() {
    // Each request gets a unique ID; responses can arrive in any order.
    fl::wasm_fetch.get("https://httpbin.org/json")
        .response([](const fl::net::http::Response& resp) {
            FL_WARN("Request 1 completed: " << resp.text());
        });

    fl::wasm_fetch.get("https://httpbin.org/uuid")
        .response([](const fl::net::http::Response& resp) {
            FL_WARN("Request 2 completed: " << resp.text());
        });
}
```

### Error Handling

```cpp
fl::wasm_fetch.get("https://invalid-url-that-fails.com/test")
    .response([](const fl::net::http::Response& resp) {
        if (!resp.ok()) {
            FL_WARN("Request failed: " << resp.text());
        }
    });
```

## Technical Details

### Architecture

1. **C++ Request**: `fl::wasm_fetch.get(url).response(callback)` stores the callback and calls JavaScript
2. **JavaScript Fetch**: `js_fetch_async()` in `platforms/wasm/compiler/js_library.js` uses the native `fetch()` API
3. **Async Response**: JavaScript calls back to C++ via exported functions
4. **C++ Callback**: The user callback is invoked with the response

### Implementation Components

- **`js_fetch.h`**: `WasmFetch` and `WasmFetchRequest`, plus the global `fl::wasm_fetch`
- **`js_fetch.cpp.hpp`**: Callback storage and the C++ side of the bridge
- **`js_fetch_async()`**: JavaScript library function (`addToLibrary`) that performs the fetch with a request ID
- **`js_fetch_success_callback()`**: Called by JavaScript on success (with request ID)
- **`js_fetch_error_callback()`**: Called by JavaScript on error (with request ID)

### Concurrent Request Architecture

Each request gets a unique `u32` ID. A private `WasmFetchCallbackManager` (accessed through `fl::Singleton`) keeps the pending callbacks in an `fl::flat_map` under an `fl::mutex`, and `takeCallback()` removes and returns a callback as an `fl::optional`.

### JavaScript Integration

```javascript
// platforms/wasm/compiler/js_library.js (abridged)
js_fetch_async: function(requestId, urlPtr) {
  fetch(UTF8ToString(urlPtr))
    .then(function(response) {
      if (!response.ok) {
        throw new Error('HTTP ' + response.status + ': ' + response.statusText);
      }
      return response.text();
    })
    .then(function(text) {
      Module._js_fetch_success_callback(requestId, stringToUTF8OnStack(text));
    })
    .catch(function(error) {
      Module._js_fetch_error_callback(requestId, stringToUTF8OnStack(error.message));
    });
},
```

```cpp
// C++ callback functions exported to JavaScript
extern "C" EMSCRIPTEN_KEEPALIVE void js_fetch_success_callback(fl::u32 request_id, const char* content);
extern "C" EMSCRIPTEN_KEEPALIVE void js_fetch_error_callback(fl::u32 request_id, const char* error_message);
```

## Requirements

### Build Configuration

The following Emscripten flags are set in `src/platforms/wasm/compiler/build_flags.toml`:

```toml
# Export callback functions for JavaScript (list abridged)
"-sEXPORTED_FUNCTIONS=[..., '_js_fetch_success_callback', '_js_fetch_error_callback']"

# Threading support
"-pthread"
"-sPROXY_TO_PTHREAD"
"-sPTHREAD_POOL_SIZE=4"
```

**Note**: Asyncify flags are NOT required. FastLED WASM uses dedicated Web Workers (PROXY_TO_PTHREAD) for background execution, providing true threading without Asyncify's async emulation. Asyncify was removed in 2025-01 to reduce binary size (44.4% reduction) and fix audio reactive mode issues.

### Browser Requirements

- Modern browser with native `fetch()` support
- JavaScript enabled
- CORS configuration for cross-origin requests

## Example Projects

- **`examples/Asio/Client/Client.ino`**: Tutorial for the promise-based `fl::net::http::fetch_get()` API

## Platform Support

- **WASM/Browser**: Uses the browser's `fetch()`
- **Host builds with `FASTLED_HAS_NETWORKING`**: Uses native sockets
- **Embedded without networking**: Immediate error response (HTTP 501 "Not Implemented")

## Limitations

- **GET requests only** through `wasm_fetch` and the simple `fetch()` callback form
- **Text responses**: The body is passed as a C string, so binary data is not supported
- **Status codes**: In WASM, a successful response is reported as 200; failures are reported as status 0
- **CORS dependent**: Cross-origin requests require proper CORS headers

## Error Types

- **Network Errors**: Connection failures, timeouts, DNS resolution failures
- **HTTP Errors**: 4xx/5xx status codes with status text
- **JavaScript Errors**: Malformed URLs, browser security restrictions

All WASM errors are delivered to the same callback with a "Fetch Error:" prefix in the body.

## Implementation Notes

- **Memory Management**: Callbacks are automatically cleaned up after execution
- **Thread Safety**: Mutex-protected map of pending callbacks, one entry per request
- **Debugging**: Comprehensive logging via `FL_WARN` for troubleshooting
