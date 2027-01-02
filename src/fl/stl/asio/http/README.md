# HTTP Streaming Transport Layer Architecture

## Overview

This module provides HTTP/1.1 streaming transport for FastLED's JSON-RPC system, enabling bidirectional communication over HTTP using chunked transfer encoding. The transport supports three RPC modes: SYNC (immediate response), ASYNC (ACK + later result), and ASYNC_STREAM (ACK + multiple updates + final result).

Networking classes are only compiled when `FASTLED_HAS_NETWORKING` is defined (host builds define it in `platforms/stub/is_stub.h`).

This directory (`fl/stl/asio/http/`) holds the parser, connection state machine and native client/server. The streaming transport and chunked encoding live in `fl/net/http/`. A separate, simpler route-based HTTP server, `fl::asio::http::Server`, is in `server.h`.

## Architecture Components

### Component Hierarchy

```
fl::Remote (application layer)
    |  readRequest() / writeResponse()
    v
fl::net::http::HttpStreamTransport (base transport)
    |
    v
fl::net::http::HttpStreamClient / HttpStreamServer
    |
    v
fl::NativeHttpClient / fl::NativeHttpServer
    |
    v
fl::asio::ip::tcp::socket / acceptor
```

`ChunkedReader` / `ChunkedWriter` do the HTTP/1.1 framing, and `fl::HttpConnection` tracks connection state.

### Core Components

Signatures below are abridged; see the headers for the full interface.

#### 1. ChunkedReader / ChunkedWriter (`fl/net/http/chunked_encoding.h`)

```cpp
namespace fl::net::http {
class ChunkedReader {
public:
    void feed(fl::span<const fl::u8> data);
    bool hasChunk() const;
    ChunkedReadResult readChunk(fl::span<fl::u8> out);  // status + bytes in `out`
    size_t nextChunkSize() const;
    bool isFinal() const;
    bool hasError() const;
    void reset();
};

class ChunkedWriter {
public:
    size_t writeChunk(fl::span<const fl::u8> data, fl::span<fl::u8> out);
    size_t writeFinal(fl::span<fl::u8> out);
    static size_t chunkOverhead(size_t dataLen);
};
}
```

**Chunked Encoding Format**:
```
<chunk-size-hex>\r\n
<chunk-data>
\r\n
<chunk-size-hex>\r\n
<chunk-data>
\r\n
...
0\r\n
\r\n
```

---

#### 2. HTTP parsers (`http_parser.h`)

`fl::HttpRequestParser` and `fl::HttpResponseParser` accept bytes with `feed(fl::span<const fl::u8>)`, report `isComplete()` / `hasError()`, and return `fl::shared_ptr<const HttpRequest>` / `fl::shared_ptr<const HttpResponse>` from `getRequest()` / `getResponse()`. Headers are stored in a `fl::flat_map`, bodies (already de-chunked) in a `fl::vector<fl::u8>`.

---

#### 3. HttpConnection (`connection.h`)

A socket-independent state machine. It does no I/O itself: the owner reports events (`onConnected()`, `onDisconnected()`, `onError()`) and calls `update(currentTimeMs)`.

```cpp
namespace fl {
enum class ConnectionState { DISCONNECTED, CONNECTING, CONNECTED, RECONNECTING, CLOSED };

struct ConnectionConfig {
    u32 reconnectInitialDelayMs = 1000;
    u32 reconnectMaxDelayMs = 30000;
    u32 reconnectBackoffMultiplier = 2;
    u32 heartbeatIntervalMs = 30000;
    u32 connectionTimeoutMs = 60000;
    u32 maxReconnectAttempts = 0;  // 0 = unlimited
};
}
```

---

#### 4. NativeHttpClient / NativeHttpServer (`native_client.h`, `native_server.h`)

Socket wrappers in namespace `fl`, built on `fl::asio::ip::tcp`.

- `NativeHttpClient(host, port, config = {})`: `connect()`, `disconnect()`, `close()`, `send(span)`, `recv(span)`, `update(ms)`
- `NativeHttpServer(port, config = {})`: `start()`, `stop()`, `acceptClients()`, `send(clientId, span)`, `recv(clientId, span)`, `broadcast(span)`, `getClientIds()`

---

#### 5. HttpStreamTransport (`fl/net/http/stream_transport.h`)

Base class of the client and server.

- `connect()`, `disconnect()`, `isConnected()`
- `readRequest()` / `writeResponse(json)` for use as `Remote` callbacks
- `rpc(method, params)` returns `fl::task::Promise<fl::json>`; `rpcStream(method, params)` returns a `StreamHandle` with `onData()`, `then()`, `catch_()`
- `update(currentTimeMs)`: sends heartbeats, detects timeouts, reads incoming data
- `setHeartbeatInterval(ms)`, `setTimeout(ms)`, `setOnConnect(fn)`, `setOnDisconnect(fn)`

---

#### 6. HttpStreamClient (`fl/net/http/stream_client.h`)

`HttpStreamClient(host, port = 8080, heartbeatIntervalMs = 30000)`

**Usage Example (Client)**:
```cpp
#include <FastLED.h>
#include "fl/net/http/stream_client.h"

fl::net::http::HttpStreamClient client("localhost", 8080);

void setup() {
    client.connect();
}

uint32_t lastAttempt = 0;

void loop() {
    uint32_t now = millis();
    // The client does not reconnect by itself. connect() can block, so retry
    // at most every 2 seconds.
    if (!client.isConnected() && now - lastAttempt > 2000) {
        lastAttempt = now;
        client.update(now);  // registers the disconnect before reconnecting
        client.connect();
    }
    client.update(now);
}
```

---

#### 7. HttpStreamServer (`fl/net/http/stream_server.h`)

`HttpStreamServer(port = 8080, heartbeatIntervalMs = 30000)`. `connect()` starts listening and `disconnect()` stops it. Writes are broadcast to all connected clients.

**Usage Example (Server)**:
```cpp
#include <FastLED.h>
#include "fl/remote/remote.h"
#include "fl/remote/rpc/response_send.h"
#include "fl/net/http/stream_server.h"

fl::net::http::HttpStreamServer server(8080);

fl::Remote remote(
    []() { return server.readRequest(); },
    [](const fl::json& r) { server.writeResponse(r); }
);

void setup() {
    remote.bind("add", [](int a, int b) { return a + b; });
    remote.bindAsync("longTask", [](fl::ResponseSend& send, const fl::json& params) {
        // ACK already sent; `send` is only valid inside this callback
        send.send(fl::json(42));
    });
    server.connect();
}

void loop() {
    server.acceptClients();  // update() does not accept connections
    server.update(millis());
    remote.update(millis());

    if (!server.isConnected()) {
        // The listener stops after 60 s (the default timeout) without received
        // data. update() must see the stop before connect() restarts it.
        server.update(millis());
        server.connect();
    }
}
```

---

## HTTP Streaming RPC Protocol

The wire format (request and response headers, ACK, stream updates, heartbeat) is specified in [PROTOCOL.md](PROTOCOL.md). In short: one JSON message per chunk over `POST /rpc`; `ASYNC` and `ASYNC_STREAM` first send `{"result":{"acknowledged":true}}`.

---

## Connection Lifecycle

```
[DISCONNECTED] --connect()--> [CONNECTING] --success--> [CONNECTED]
       ^                           |                         |
       |                          fail                     error
       |                           |                         |
       +--<no retry>--------------+                         |
       |                                                     |
       +--<retry>----------------> [RECONNECTING] <---------+
                                        |
                                  exponential backoff
                                  (1s, 2s, 4s, ..., 30s)
                                        |
                                    retry connect()
```

**States**:
- `DISCONNECTED`: Initial state, no connection
- `CONNECTING`: Connection attempt in progress
- `CONNECTED`: Connection established, ready for I/O
- `RECONNECTING`: Waiting for the next attempt (exponential backoff)
- `CLOSED`: Connection permanently closed (no reconnect)

This is the `HttpConnection` state machine. The owner performs the actual retry; neither `HttpStreamClient` nor `HttpStreamServer` currently does this on its own, so call `connect()` again as the usage examples above show.

**Timeouts**:
- Stream transport timeout (`setTimeout`, default 60s): max time without received data before disconnect
- Heartbeat interval (default 30s): `rpc.ping` interval

---

## Data Flow

### Client Request Flow

```
client.rpc(method, params)
    -> writeResponse(jsonrpc) -> ChunkedWriter::writeChunk -> NativeHttpClient::send -> TCP
```

### Server Response Flow

```
TCP -> NativeHttpServer::recv -> ChunkedReader -> HttpStreamServer::readRequest()
    -> Remote::update() -> user RPC function
    -> ResponseSink -> writeResponse() -> ChunkedWriter -> NativeHttpServer::broadcast -> TCP
```

---

## Error Handling

- **Malformed chunk**: the server disconnects that client; the client disconnects and fails pending requests
- **Bad request headers**: the server disconnects the client
- **Unparseable JSON**: the message is dropped
- **RPC errors**: JSON-RPC error responses (`-32600` to `-32603`); the client rejects the pending promise
- **Heartbeat timeout**: nothing received within the timeout, so the connection is dropped and pending requests fail

---

## Platform Support

### Native Platform (POSIX Sockets)

**Supported**:
- Linux (POSIX)
- macOS (POSIX)
- Windows (Winsock2, POSIX-like API)

**Implementation**:
- `NativeHttpClient` uses POSIX `socket()`, `connect()`, `send()`, `recv()`
- `NativeHttpServer` uses POSIX `bind()`, `listen()`, `accept()`
- `NativeHttpServer` uses non-blocking sockets and polls each client in turn (no `select()` or `poll()`)

### Embedded Platforms

The streaming transport is built only where `FASTLED_HAS_NETWORKING` is defined. ESP-IDF support is not implemented here.

---

## Testing

Unit tests are in `tests/unit/fl/net/http/` and `tests/unit/fl/stl/asio/http/`.

### Examples

1. **RpcServer**: server with SYNC/ASYNC/ASYNC_STREAM methods (`examples/Asio/RpcServer/`)
2. **RpcClient**: client calling server methods (`examples/Asio/RpcClient/`)
3. **RpcBidirectional**: client and server in one process, loopback (`examples/Asio/RpcBidirectional/`)

---

## Performance Considerations

### Latency

- **Chunked encoding overhead**: Minimal (~10 bytes per chunk)
- **HTTP overhead**: ~100 bytes per request/response (headers)
- **JSON parsing**: Optimized with FastLED's native JSON parser

### Throughput

- **Single connection**: ~1000 req/s on localhost (native platform)
- **Multiple connections**: Server scales with thread pool (future)
- **Streaming**: Multiple responses per request, minimal latency

### Memory

- **Per-connection overhead**: ~1KB (buffers, state)
- **Per-request overhead**: ~256 bytes (request/response objects)
- **Chunked buffers**: Dynamic allocation, freed after chunk processed

---

## Security Considerations

### NOT Implemented

This is a basic transport layer for development/testing. The following security features are **NOT implemented**:

- ❌ **Authentication**: No user authentication, all requests accepted
- ❌ **Authorization**: No access control, all methods callable
- ❌ **Encryption**: Plain HTTP (not HTTPS), no TLS/SSL
- ❌ **Input validation**: Minimal validation, assumes trusted clients
- ❌ **Rate limiting**: No request rate limiting
- ❌ **DoS protection**: No protection against denial-of-service

**For Production Use**: Add HTTPS (TLS), authentication (tokens, OAuth), and rate limiting
