# fl/remote Architecture

## Overview

The `fl/remote` module provides an ad-hoc JSON-RPC-inspired server for FastLED with a clean separation between **transport** (I/O) and **application logic** (RPC dispatch).

**Note:** This is NOT strict JSON-RPC 2.0, but a simplified ad-hoc protocol inspired by JSON-RPC.

## Layer Architecture

```
┌───────────────────────────────────┐
│  fl::Remote (RPC Server)          │  <- Application Layer
│  - Method registration            │
│  - Request dispatch               │
│  - Scheduling                     │
└─────────────┬─────────────────────┘
              │
     ┌────────┴────────┐
     │ Factory Functions│  <- Composition Layer
     │ (or Callbacks)   │
     └────────┬────────┘
              │
         ┌───▼────────────────────────┐
         │ Transport Layer            │
         │ ┌─────────┐  ┌──────────┐ │
         │ │ Serial  │  │   HTTP   │ │
         │ └─────────┘  └──────────┘ │
         └────────────────────────────┘
```

## Layers

### 1. Transport Layer (`fl/remote/transport/`)

**Purpose**: I/O operations for different transport mechanisms (Serial, HTTP, etc.)

#### Serial Transport (`transport/serial.h`)

**Files:**
- `serial.h` - Public API for serial I/O
- `serial.cpp.hpp` - Implementation of serialization functions

**Functions:**
- `readSerialLine<T>(serial)` - Read line from any serial-like object
- `writeSerialLine<T>(serial, str)` - Write line to any serial-like object
- `formatJsonResponse(json, prefix)` - Serialize JSON to compact string with prefix

**Optimizations:**
- **Zero-copy prefix stripping**: Uses `fl::string_view` to avoid allocations
- **Zero-copy trimming**: Pointer arithmetic instead of string copies
- **Compact JSON**: Strips newlines for serial transmission
- **Single allocation**: Only copies once for final JSON parsing

#### HTTP Streaming Transport (`fl/net/http/`, `fl/stl/asio/http/`)

**Purpose**: HTTP/1.1 streaming with chunked transfer encoding for bidirectional JSON-RPC. Only available when `FASTLED_HAS_NETWORKING` is defined (host/native builds and platforms with networking).

**Files:**
- `fl/net/http/stream_transport.h/.cpp.hpp` - Base class for HTTP streaming
- `fl/net/http/stream_server.h/.cpp.hpp` - Server-side implementation
- `fl/net/http/stream_client.h/.cpp.hpp` - Client-side implementation
- `fl/net/http/chunked_encoding.h/.cpp.hpp` - HTTP chunked encoding parser
- `fl/stl/asio/http/http_parser.h/.cpp.hpp` - HTTP request/response parser
- `fl/stl/asio/http/connection.h/.cpp.hpp` - Connection lifecycle management
- `fl/stl/asio/http/native_server.h/.cpp.hpp` - Native platform server (POSIX sockets)
- `fl/stl/asio/http/native_client.h/.cpp.hpp` - Native platform client (POSIX sockets)
- `fl/stl/asio/http/PROTOCOL.md` - Full protocol specification

The classes live in namespace `fl::net::http`.

**Classes:**

**`HttpStreamTransport` (abstract base)**:
- `readRequest()` / `writeResponse()` plug into `RequestSource` / `ResponseSink` callbacks
- Manages HTTP connection lifecycle (abstract connect/disconnect)
- Handles chunked encoding/decoding (ChunkedReader/ChunkedWriter)
- Implements heartbeat/keepalive (configurable interval, default 30s)
- Provides timeout detection (configurable, default 60s)
- Connection state callbacks (onConnect/onDisconnect)

**`HttpStreamServer`**:
- Extends `HttpStreamTransport`
- Accepts incoming HTTP POST requests to `/rpc` endpoint
- Sends chunked HTTP responses with proper headers
- Handles multiple concurrent clients (broadcast to all clients)
- Uses `NativeHttpServer` for socket I/O

**`HttpStreamClient`**:
- Extends `HttpStreamTransport`
- Sends HTTP POST requests to `/rpc` endpoint
- Receives HTTP responses with chunked encoding
- Does not reconnect on its own: call `connect()` again after a disconnect
- Uses `NativeHttpClient` for socket I/O

**RPC Modes Supported**:
- **SYNC**: Regular HTTP request/response (immediate result)
- **ASYNC**: ACK immediately over stream, result later
- **ASYNC_STREAM**: ACK + multiple streaming updates until `sendFinal()`

**Protocol Features**:
- **HTTP/1.1**: Standard HTTP protocol
- **Chunked Transfer Encoding**: Streaming message framing
- **JSON-RPC 2.0**: Messages use JSON-RPC 2.0 envelopes
- **Long-lived connections**: Persistent connections with keep-alive
- **Heartbeat protocol**: `rpc.ping` notification every N seconds (configurable)
- **Reconnect backoff**: `HttpConnection` tracks exponential backoff (1s → 2s → 4s → max 30s); neither the server nor the client reconnects by itself
- **Timeout detection**: Disconnects if no data received within timeout

**Key Property**: Network-based transport with heartbeat and timeout detection

### 2. Composition Layer (Factory Functions in `transport/serial.h`)

**Purpose**: Combine transport I/O with JSON parsing for fl::Remote

**Functions:**
- `createSerialRequestSource(prefix)` - Composes:
  1. Read a line from serial if data is available (waits up to 1 s for the newline)
  2. Strip prefix using `string_view` (zero-copy)
  3. Trim whitespace using `string_view` (zero-copy)
  4. Skip lines that do not start with `{`, then parse JSON
  5. Return `fl::optional<fl::json>`

- `createSerialResponseSink(prefix)` (default prefix `"REMOTE: "`) - Composes:
  1. Serialize JSON to compact string
  2. Add prefix to response
  3. Write line to serial

**Key Property**: Factory functions return callbacks for fl::Remote constructor

### 3. Application Layer (`fl/remote/remote.h`)

**Purpose**: High-level RPC server

**Functionality:**
- Method registration (`bind()`)
- Request routing and dispatch
- Response generation
- Scheduled execution

## Design Rationale

### Why Separate Transport and Application Logic?

1. **Reusability**: Transport layer can be used for different protocols (custom JSON, JSONL, etc.)
2. **Testability**: I/O functions are easily testable with mock objects
3. **Flexibility**: Easy to add new transports (HTTP, WebSocket, UART, etc.)
4. **Performance**: Zero-copy optimizations minimize allocations

### Zero-Copy Optimization

The transport layer uses `fl::string_view` to avoid unnecessary string allocations:

```cpp
// OLD: 3 allocations
fl::string input = line.value();           // Copy 1
input = input.substr(prefixLen);           // Copy 2
input = input.trim();                      // Copy 3

// NEW: 1 allocation
fl::string_view view = line.value();       // Zero-copy reference
view.remove_prefix(prefixLen);             // Pointer arithmetic
// ... trim using remove_prefix/remove_suffix
fl::string input(view);                    // Single copy for JSON parsing
```

### Example: Using HTTP Streaming Transport

```cpp
#include <FastLED.h>
#include "fl/remote/remote.h"
#include "fl/remote/rpc/response_send.h"
#include "fl/net/http/stream_server.h"

auto transport = fl::make_shared<fl::net::http::HttpStreamServer>(8080);

// Create Remote with callbacks
fl::Remote remote(
    []() { return transport->readRequest(); },
    [](const fl::json& r) { transport->writeResponse(r); }
);

void setup() {
    // Register SYNC method
    remote.bind("add", [](int a, int b) { return a + b; });

    // Register ASYNC method (params arrive as a JSON array)
    remote.bindAsync("longTask", [](fl::ResponseSend& response, const fl::json& params) {
        // The ACK has already been sent
        int duration = params[0].as_int().value_or(0);
        response.send(fl::json(duration * 2));
    }, fl::RpcMode::ASYNC);

    transport->connect();  // start listening
}

void loop() {
    transport->acceptClients();   // Accept new connections; update() does not
    transport->update(millis());  // Handle HTTP I/O
    remote.update(millis());      // Process RPC requests

    if (!transport->isConnected()) {
        // The listener stops after 60 s (the default timeout) without received
        // data. update() must see the stop before connect() restarts it.
        transport->update(millis());
        transport->connect();
    }
}
```

A complete sketch is in `examples/Asio/RpcServer/RpcServer.ino`.

### Example: Custom JSONL Protocol

```cpp
// Custom JSONL streaming protocol
#include "fl/remote/transport/serial.h"

inline fl::function<fl::optional<fl::json>()>
createJsonlRequestSource() {
    return []() -> fl::optional<fl::json> {
        // Reuse transport layer for I/O
        fl::SerialReader serial;
        auto line = fl::readSerialLine(serial);
        if (!line.has_value()) return fl::nullopt;

        // Parse JSON directly
        return fl::json::parse(line.value());
    };
}
```

## File Organization

```
fl/remote/
├── remote.h                          # High-level RPC server
├── remote.cpp.hpp
├── types.h                           # RpcResult, clear flags
├── rpc/
│   ├── rpc.h                         # RPC function binding and dispatch
│   ├── rpc.cpp.hpp
│   ├── rpc_mode.h                    # RPC modes (SYNC, ASYNC, ASYNC_STREAM)
│   ├── rpc_registry.h                # RPC method registry
│   ├── response_send.h               # Response API for ASYNC methods
│   ├── response_stream.h             # Streamed response output
│   ├── response_aware_traits.h       # Type traits for ResponseSend detection
│   ├── response_aware_binding.h      # Invoker for response-aware methods
│   ├── server.h                      # RequestSource/ResponseSink types
│   └── _build.cpp.hpp
└── transport/
    ├── serial.h                      # Serial I/O + factory functions
    ├── serial.cpp.hpp                # formatJsonResponse implementation
    └── _build.cpp.hpp
```

The HTTP transport files are listed above under `fl/net/http/` and `fl/stl/asio/http/`.

## Protocol Formats

### Serial Transport Protocol

The serial transport uses a simplified JSON-RPC-inspired format (NOT strict JSON-RPC 2.0):

**Request:**
```json
{
  "method": "functionName",
  "params": [arg1, arg2, ...],
  "id": 123,
  "timestamp": 1000  // Optional, for scheduled execution
}
```

**Response:**
```json
{
  "jsonrpc": "2.0",
  "result": value,
  "id": 123
}
```

**Error Response:**
```json
{
  "jsonrpc": "2.0",
  "error": {"code": -32601, "message": "Method not found"},
  "id": 123
}
```

### HTTP Streaming Protocol

The HTTP transport uses JSON-RPC 2.0 envelopes with three RPC modes. `ASYNC` and `ASYNC_STREAM` require a large-memory target.

#### SYNC Mode (Immediate Response)
```
Client → Server: POST /rpc
{"jsonrpc":"2.0","method":"add","params":[2,3],"id":1}

Server → Client:
{"jsonrpc":"2.0","result":5,"id":1}
```

#### ASYNC Mode (ACK + Result)
```
Client → Server: POST /rpc
{"jsonrpc":"2.0","method":"longTask","params":[1000],"id":2}

Server → Client (immediate):
{"jsonrpc":"2.0","id":2,"result":{"acknowledged":true}}

Server → Client (later):
{"jsonrpc":"2.0","result":2000,"id":2}
```

#### ASYNC_STREAM Mode (ACK + Updates + Final)
```
Client → Server: POST /rpc
{"jsonrpc":"2.0","method":"streamData","params":[3],"id":3}

Server → Client (immediate):
{"jsonrpc":"2.0","id":3,"result":{"acknowledged":true}}

Server → Client (streaming updates):
{"jsonrpc":"2.0","result":{"update":0},"id":3}
{"jsonrpc":"2.0","result":{"update":1},"id":3}
{"jsonrpc":"2.0","result":{"update":2},"id":3}

Server → Client (final):
{"jsonrpc":"2.0","result":{"value":3,"stop":true},"id":3}
```

**Protocol Details**: See [`fl/stl/asio/http/PROTOCOL.md`](../stl/asio/http/PROTOCOL.md) for complete specification.

**Migration Guide**: See [`docs/RPC_HTTP_STREAMING.md`](../../../docs/RPC_HTTP_STREAMING.md) for migration from Serial to HTTP.

## RPC Modes and Response Handling

FastLED's RPC system supports three modes for different use cases:

### SYNC Mode (Default)

**Use case**: Simple request/response with immediate result.

**Registration**:
```cpp
remote.bind("add", [](int a, int b) {
    return a + b;  // Result sent immediately
});
```

**Flow**: Request → Process → Response

### ASYNC Mode

**Use case**: Long-running tasks where immediate response is not possible.

**Registration**:
```cpp
remote.bindAsync("longTask", [](fl::ResponseSend& response, const fl::json& params) {
    // ACK sent automatically
    int duration = params[0].as_int().value_or(0);
    response.send(fl::json(duration * 2));
}, fl::RpcMode::ASYNC);
```

`ResponseSend` is a local object that is destroyed when your function returns, so do not keep a reference to it. To answer later, call `remote.sendAsyncResponse("longTask", result)` instead (one outstanding request is tracked per method name).

**Flow**: Request → ACK → [processing] → Response

### ASYNC_STREAM Mode

**Use case**: Progressive tasks with incremental updates (progress bars, data streaming).

**Registration**:
```cpp
remote.bindAsync("streamData", [](fl::ResponseSend& response, const fl::json& params) {
    // ACK sent automatically
    int count = params[0].as_int().value_or(0);

    for (int i = 0; i < count; i++) {
        response.sendUpdate(fl::json(i));  // Send update
    }

    response.sendFinal(fl::json(count));  // Send final with "stop: true"
}, fl::RpcMode::ASYNC_STREAM);
```

For updates sent after the function returns, use `remote.sendStreamUpdate(method, json)` and `remote.sendStreamFinal(method, json)`.

**Flow**: Request → ACK → [updates] → Final Response

### ResponseSend API

The `ResponseSend` class provides three methods for ASYNC/ASYNC_STREAM modes:

```cpp
class ResponseSend {
public:
    // ASYNC: Send final result
    void send(const fl::json& result);

    // ASYNC_STREAM: Send update (no "stop" marker)
    void sendUpdate(const fl::json& update);

    // ASYNC_STREAM: Send final result (with "stop: true")
    void sendFinal(const fl::json& result);
};
```

**Note**: The ACK is sent automatically (when the request has an `id`) before a response-aware method runs. You only need to call `send()`, `sendUpdate()`, or `sendFinal()` for the actual results.

## Migration Notes

### From Old API (fastled3)

**Key Changes:**
- Removed protocol normalization layer (no more `normalizeJsonRpcRequest()`)
- Removed schema filtering (no more `filterSchemaResponse()`)
- Renamed `FlSerialIn` → `SerialReader`, `FlSerialOut` → `SerialWriter`
- Added zero-copy string_view optimizations
- Simplified to direct JSON parsing

### From Serial to HTTP Transport

See [`docs/RPC_HTTP_STREAMING.md`](../../../docs/RPC_HTTP_STREAMING.md) for complete migration guide.

**Key Changes:**
- Replace the serial source/sink callbacks with callbacks that call the HTTP transport
- Create `HttpStreamServer` or `HttpStreamClient` transport object and call `connect()`
- Add `transport->acceptClients()` (server only) and `transport->update(millis())` to loop
- Configure heartbeat/timeout settings
- Use connection state callbacks for reconnection handling

## Sequence Diagrams

### SYNC Mode (Immediate Response)

```
┌──────┐                 ┌────────┐
│Client│                 │Server  │
└──┬───┘                 └───┬────┘
   │ {"method":"add",       │
   │  "params":[2,3],"id":1}│
   ├──────────────────────>│
   │                        │ (process)
   │ {"result":5,"id":1}    │
   │<───────────────────────┤
   │                        │
```

### ASYNC Mode (ACK + Result)

```
┌──────┐                 ┌────────┐
│Client│                 │Server  │
└──┬───┘                 └───┬────┘
   │ {"method":"longTask",  │
   │  "params":[1000],"id":2}│
   ├──────────────────────>│
   │ {"result":{"acknowledged":true},"id":2}
   │<───────────────────────┤
   │                        │
   │                        │ (handler runs)   
   │                        │
   │ {"result":2000,"id":2} │
   │<───────────────────────┤
   │                        │
```

### ASYNC_STREAM Mode (ACK + Updates + Final)

```
┌──────┐                 ┌────────┐
│Client│                 │Server  │
└──┬───┘                 └───┬────┘
   │ {"method":"streamData",│
   │  "params":[3],"id":3}  │
   ├──────────────────────>│
   │ {"result":{"acknowledged":true},"id":3}
   │<───────────────────────┤
   │                        │
   │ {"result":{"update":0}}│
   │<───────────────────────┤
   │ {"result":{"update":1}}│
   │<───────────────────────┤
   │ {"result":{"update":2}}│
   │<───────────────────────┤
   │ {"result":{"value":3,"stop":true}}
   │<───────────────────────┤
   │                        │
```

## Component Diagram

```
┌─────────────────────────────────────────────────────────────────────┐
│                         fl::Remote                                  │
│  ┌───────────────────────────────────────────────────────────────┐ │
│  │                    RPC Registry                                │ │
│  │  ┌──────────┐  ┌──────────┐  ┌──────────────┐                │ │
│  │  │   SYNC   │  │  ASYNC   │  │ASYNC_STREAM  │                │ │
│  │  │ Methods  │  │ Methods  │  │   Methods    │                │ │
│  │  └──────────┘  └──────────┘  └──────────────┘                │ │
│  └───────────────────────────────────────────────────────────────┘ │
│                             │                                       │
│                             │ (dispatch)                            │
│                             ▼                                       │
│  ┌───────────────────────────────────────────────────────────────┐ │
│  │                  Response Handling                             │ │
│  │  ┌──────────┐  ┌──────────┐  ┌──────────────┐                │ │
│  │  │ Direct   │  │   ACK +  │  │  ACK + Updates│                │ │
│  │  │ Response │  │  Result  │  │    + Final   │                │ │
│  │  └──────────┘  └──────────┘  └──────────────┘                │ │
│  └───────────────────────────────────────────────────────────────┘ │
└─────────────────────────────────────────────────────────────────────┘
                             │
                             │ (RequestSource / ResponseSink)
                             ▼
┌─────────────────────────────────────────────────────────────────────┐
│                      Transport Layer                                │
│                                                                     │
│  ┌──────────────────┐              ┌──────────────────────────┐   │
│  │ Serial Transport │              │   HTTP Streaming         │   │
│  │                  │              │                          │   │
│  │ - readSerialLine │              │ - HttpStreamServer       │   │
│  │ - writeSerialLine│              │ - HttpStreamClient       │   │
│  │ - Zero-copy      │              │ - Chunked encoding       │   │
│  │   optimization   │              │ - Heartbeat/keepalive    │   │
│  │                  │              │ - Reconnect backoff      │   │
│  └──────────────────┘              │ - Multi-client support   │   │
│                                     └──────────────────────────┘   │
└─────────────────────────────────────────────────────────────────────┘
```
