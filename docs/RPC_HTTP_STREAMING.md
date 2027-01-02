# HTTP Streaming RPC Migration Guide

## Table of Contents

1. [Overview](#overview)
2. [Quick Start](#quick-start)
3. [Migration from Serial Transport](#migration-from-serial-transport)
4. [API Reference](#api-reference)
5. [RPC Modes Explained](#rpc-modes-explained)
6. [Advanced Topics](#advanced-topics)
7. [Troubleshooting](#troubleshooting)

---

## Overview

### What is HTTP Streaming RPC?

HTTP Streaming RPC is a bidirectional communication protocol for FastLED that uses:
- **HTTP/1.1** for transport layer
- **Chunked Transfer Encoding** for streaming messages
- **JSON-RPC 2.0** for remote procedure calls
- **Long-lived connections** with heartbeat and timeout detection

This enables real-time communication between FastLED devices and desktop applications over standard HTTP.

The server accepts only `POST /rpc` requests that carry both
`Content-Type: application/json` and `Transfer-Encoding: chunked`. The classes
are in `fl::net::http` and are only compiled when `FASTLED_HAS_NETWORKING` is
defined.

### Benefits vs Serial Transport

| Feature | Serial | HTTP Streaming |
|---------|--------|----------------|
| **Network-based** | No | Yes (WiFi/Ethernet) |
| **Multiple clients** | No | Yes |
| **Bidirectional streaming** | Yes | Yes |
| **Standard protocol** | Custom | HTTP/1.1 + JSON-RPC 2.0 |
| **Web browser support** | No | No (`fetch()` cannot send the required chunked request) |
| **Automatic reconnection** | No | No (see [Reconnection](#reconnection-strategies)) |
| **Heartbeat/keepalive** | No | Yes |
| **Firewall-friendly** | N/A | Yes (uses port 80/8080) |

### When to Use Each Mode

**Use Serial Transport when:**
- Direct USB/UART connection
- Single controller ↔ device communication
- No network available
- Low latency critical (< 1ms)

**Use HTTP Streaming when:**
- Network-based communication (WiFi/Ethernet)
- Multiple clients need to connect
- Desktop control panels
- Integration with web services
- Remote monitoring/control

---

## Quick Start

### Server Setup (FastLED Device)

```cpp
#include <FastLED.h>
#include "fl/remote/remote.h"
#include "fl/remote/rpc/response_send.h"
#include "fl/net/http/stream_server.h"

// Include implementations
#include "fl/net/http/stream_server.cpp.hpp"
#include "fl/net/http/stream_transport.cpp.hpp"
#include "fl/stl/asio/http/connection.cpp.hpp"
#include "fl/net/http/chunked_encoding.cpp.hpp"
#include "fl/stl/asio/http/http_parser.cpp.hpp"
#include "fl/stl/asio/http/native_server.cpp.hpp"

#define SERVER_PORT 8080

// HTTP server transport and Remote
auto transport = fl::make_shared<fl::net::http::HttpStreamServer>(SERVER_PORT);
fl::Remote remote(
    []() { return transport->readRequest(); },
    [](const fl::json& r) { transport->writeResponse(r); }
);

void setup() {
    // Register SYNC method
    remote.bind("add", [](int a, int b) { return a + b; });

    // Register ASYNC method. The ACK is sent automatically before the handler
    // runs; the handler sends the result through `response`.
    remote.bindAsync("longTask", [](fl::ResponseSend& response, const fl::json& params) {
        int value = params[0].as_int().value_or(0);
        response.send(value * 2);
    }, fl::RpcMode::ASYNC);

    if (transport->connect()) {  // Start listening
        Serial.println("HTTP RPC Server started on port 8080");
    }
}

void loop() {
    transport->acceptClients();   // Accept new connections; update() does not
    transport->update(millis());  // Handle network I/O
    remote.update(millis());      // Process RPC requests

    if (!transport->isConnected()) {
        // The listener stops after 60 s (the default timeout) without received
        // data. update() must see the stop before connect() restarts it.
        transport->update(millis());
        transport->connect();
    }
}
```

### Client Setup (Python/curl)

**Python Example:**
```python
import json
import requests

url = "http://localhost:8080/rpc"

def call(method, params, request_id):
    body = json.dumps({"jsonrpc": "2.0", "method": method,
                       "params": params, "id": request_id}).encode()
    # Passing an iterator makes requests use chunked transfer encoding
    return requests.post(url, data=iter([body]), stream=True,
                         headers={"Content-Type": "application/json"})

response = call("add", [2, 3], 1)
for chunk in response.iter_content(chunk_size=None):
    print(chunk)  # {"jsonrpc":"2.0","result":5,"id":1}
    break
```

**curl Example** (curl chunk-encodes the body when given the header):
```bash
curl -N -X POST http://localhost:8080/rpc \
  -H "Content-Type: application/json" \
  -H "Transfer-Encoding: chunked" \
  -d '{"jsonrpc":"2.0","method":"add","params":[2,3],"id":1}'
```

The connection is long-lived, so stop curl with Ctrl+C once the reply arrives.

---

## Migration from Serial Transport

### Side-by-Side Code Comparison

#### Serial Transport

```cpp
#include "fl/remote/remote.h"
#include "fl/remote/transport/serial.h"

// Create Serial-based Remote
fl::Remote remote(fl::createSerialRequestSource(),
                  fl::createSerialResponseSink("REMOTE: "));

void setup() {
    // Register method
    remote.bind("add", [](int a, int b) { return a + b; });
}

// Update loop
void loop() {
    remote.update(millis());
}
```

#### HTTP Streaming Transport

Use the server setup from [Quick Start](#quick-start): the `Remote` is the same,
only the two callbacks change, and `loop()` also calls `transport->acceptClients()` and `transport->update()`.

### Transport Layer Changes

| Component | Serial | HTTP Streaming |
|-----------|--------|----------------|
| **Include files** | `fl/remote/transport/serial.h` | `fl/net/http/stream_server.h` + `.cpp.hpp` files |
| **Constructor** | `Remote(createSerialRequestSource(), createSerialResponseSink())` | `Remote([]{...}, []{...})` |
| **Transport object** | None (Serial built-in) | `HttpStreamServer` or `HttpStreamClient` |
| **Update loop** | `remote.update()` only | `transport->acceptClients()` (server) + `transport->update()` + `remote.update()` |
| **Configuration** | Serial baud rate | Port number + heartbeat interval |

### Callback Updates

#### Before (Serial):
```cpp
// No transport object, the factory callbacks read and write Serial
fl::Remote remote(fl::createSerialRequestSource(),
                  fl::createSerialResponseSink());
```

#### After (HTTP):
```cpp
// Transport object manages I/O, Remote uses callbacks
auto transport = fl::make_shared<fl::net::http::HttpStreamServer>(8080);
fl::Remote remote(
    [&transport]() { return transport->readRequest(); },
    [&transport](const fl::json& r) { transport->writeResponse(r); }
);
```

### Migration Checklist

- [ ] **Update includes**: Add HTTP transport headers and `.cpp.hpp` files
- [ ] **Create transport**: Replace the serial factory callbacks with an `HttpStreamServer` (device side) and its callbacks
- [ ] **Update constructor**: Use callback-based `Remote()` constructor
- [ ] **Configure port**: Choose port number (8080 recommended)
- [ ] **Add transport update**: Call `transport->acceptClients()` (server only) and `transport->update(millis())` in loop
- [ ] **Test SYNC mode**: Verify existing methods work (should be 1:1 compatible)
- [ ] **Migrate ASYNC methods**: Convert to `bindAsync()` with `ResponseSend&`
- [ ] **Test ASYNC modes**: Verify ACK + result pattern works
- [ ] **Add reconnection handling**: Use `setOnConnect()`/`setOnDisconnect()` callbacks
- [ ] **Test heartbeat**: Verify connection stays alive during idle periods
- [ ] **Test error handling**: Verify timeouts and disconnects are handled gracefully

---

## API Reference

### HttpStreamServer Class

Server-side HTTP streaming transport for native platforms (POSIX sockets).

#### Constructor
```cpp
HttpStreamServer(u16 port = 8080, u32 heartbeatIntervalMs = 30000);
```
- `port`: TCP port to listen on (e.g., 8080)
- `heartbeatIntervalMs`: Heartbeat interval in milliseconds (default: 30s)

#### Methods
```cpp
// Connection management
bool connect();           // Start listening (call in setup())
void disconnect();        // Stop server and close all clients
bool isConnected() const; // Returns true if any client connected

// RequestSource/ResponseSink implementation
fl::optional<fl::json> readRequest();
void writeResponse(const fl::json& response);

// Update loop (MUST call in loop())
void update(uint32_t currentTimeMs);

// Configuration
void setHeartbeatInterval(uint32_t intervalMs);
void setTimeout(uint32_t timeoutMs);
uint32_t getHeartbeatInterval() const;
uint32_t getTimeout() const;

// Callbacks
void setOnConnect(StateCallback callback);
void setOnDisconnect(StateCallback callback);

// Server only
void acceptClients();  // MUST call in loop(): update() does not accept connections
size_t getClientCount() const;
fl::vector<u32> getClientIds() const;
void disconnectClient(u32 clientId);
```

#### Example
```cpp
auto transport = fl::make_shared<fl::net::http::HttpStreamServer>(8080);
transport->setHeartbeatInterval(60000); // 60s heartbeat
transport->setTimeout(120000);          // 120s timeout
transport->setOnConnect([]() { Serial.println("Listening"); });

void loop() {
    transport->acceptClients();
    transport->update(millis());
    remote.update(millis());

    if (!transport->isConnected()) {  // see Reconnection Strategies
        transport->update(millis());
        transport->connect();
    }
}
```

---

### HttpStreamClient Class

Client-side HTTP streaming transport for native platforms.

#### Constructor
```cpp
HttpStreamClient(const fl::string& host, u16 port = 8080, u32 heartbeatIntervalMs = 30000);
```
- `host`: Server hostname/IP (e.g., "localhost" or "192.168.1.100")
- `port`: Server port (e.g., 8080)
- `heartbeatIntervalMs`: Heartbeat interval in milliseconds (default: 30s)

#### Methods
```cpp
// Connection management
bool connect();           // Connect to server
void disconnect();        // Close connection
bool isConnected() const; // Returns true if connected

// RequestSource/ResponseSink implementation
fl::optional<fl::json> readRequest();
void writeResponse(const fl::json& response);

// Calling the remote side
fl::task::Promise<fl::json> rpc(const fl::string& method, const fl::json& params);
StreamHandle rpcStream(const fl::string& method, const fl::json& params);

// Update loop (MUST call in loop())
void update(u32 currentTimeMs);

// Configuration
void setHeartbeatInterval(u32 intervalMs);
void setTimeout(u32 timeoutMs);
u32 getHeartbeatInterval() const;
u32 getTimeout() const;

// Callbacks
void setOnConnect(StateCallback callback);
void setOnDisconnect(StateCallback callback);
```

#### Example
```cpp
auto transport = fl::make_shared<fl::net::http::HttpStreamClient>("localhost", 8080);
transport->setOnConnect([]() { Serial.println("Connected to server"); });
transport->setOnDisconnect([]() { Serial.println("Disconnected from server"); });

void loop() {
    transport->update(millis());
    remote.update(millis());
}
```

---

### HttpStreamTransport Base Class

Abstract base class for HTTP streaming transports. Both `HttpStreamServer` and `HttpStreamClient` inherit from this class.

#### Protected Interface (for subclasses)
```cpp
// Subclasses implement platform-specific I/O
virtual int sendData(fl::span<const u8> data) = 0;
virtual int recvData(fl::span<u8> buffer) = 0;
virtual bool connect() = 0;
virtual void disconnect() = 0;
virtual bool isConnected() const = 0;
```

#### Features
- Automatic chunked encoding/decoding
- Heartbeat protocol (`rpc.ping` notifications)
- Timeout detection
- Connection state callbacks
- JSON-RPC message filtering (removes heartbeat messages)

---

### Configuration Options

#### Heartbeat Interval
Controls how often heartbeat messages are sent to keep connection alive.

```cpp
transport->setHeartbeatInterval(30000);  // 30 seconds (default)
transport->setHeartbeatInterval(60000);  // 60 seconds
```

**Recommendation**: 30-60 seconds for most applications.

#### Timeout
Controls how long to wait before declaring connection dead.

```cpp
transport->setTimeout(60000);   // 60 seconds (default)
transport->setTimeout(120000);  // 120 seconds
```

**Recommendation**: 2x heartbeat interval (e.g., 60s timeout with 30s heartbeat).

#### Reconnection Strategy
`HttpStreamClient` does not reconnect by itself: call `connect()` again from
`loop()` when `isConnected()` is false. See
[Reconnection Strategies](#reconnection-strategies).

---

## RPC Modes Explained

HTTP Streaming RPC supports three modes: SYNC, ASYNC, and ASYNC_STREAM. Each mode has different response patterns.

### SYNC Mode: Immediate Response

**Use case**: Simple request/response with immediate result.

**Flow**:
1. Client sends request
2. Server processes immediately
3. Server sends response
4. Client receives result

**Code Example (Server)**:
```cpp
// Register SYNC method
remote.bind("add", [](int a, int b) {
    return a + b;  // Result sent immediately
});
```

**Code Example (Client)**:
```bash
curl -N -X POST http://localhost:8080/rpc \
  -H "Content-Type: application/json" \
  -H "Transfer-Encoding: chunked" \
  -d '{"jsonrpc":"2.0","method":"add","params":[2,3],"id":1}'

# Response (immediate):
# {"jsonrpc":"2.0","result":5,"id":1}
```

**Protocol**:
```
Client → Server: {"jsonrpc":"2.0","method":"add","params":[2,3],"id":1}
Server → Client: {"jsonrpc":"2.0","result":5,"id":1}
```

---

### ASYNC Mode: ACK + Delayed Result

**Use case**: Long-running tasks where immediate response is not possible.

**Flow**:
1. Client sends request
2. Server sends ACK immediately
3. Server runs the handler (synchronously, on the thread that calls `remote.update()`)
4. Server sends result when ready
5. Client receives result

**Code Example (Server)**:
```cpp
// Register ASYNC method
remote.bindAsync("longTask", [](fl::ResponseSend& response, const fl::json& params) {
    // The ACK was already sent
    int duration = params[0].as_int().value_or(0);
    response.send(duration * 2);  // Send the result
}, fl::RpcMode::ASYNC);
```

`ResponseSend` is only passed by reference and cannot be copied, so do not
capture it for use after the handler returns.

**Code Example (Client - Python)**, using `call()` from Quick Start:
```python
response = call("longTask", [1000], 2)
for chunk in response.iter_content(chunk_size=None):
    data = json.loads(chunk)
    result = data.get("result")
    if isinstance(result, dict) and result.get("acknowledged"):
        print("ACK received")
    elif data.get("id") == 2:
        print("Result received:", result)
        break
```

**Protocol**:
```
Client → Server: {"jsonrpc":"2.0","method":"longTask","params":[1000],"id":2}
Server → Client: {"jsonrpc":"2.0","id":2,"result":{"acknowledged":true}}
Server → Client: {"jsonrpc":"2.0","result":2000,"id":2}
```

---

### ASYNC_STREAM Mode: ACK + Multiple Updates + Final

**Use case**: Progressive tasks with incremental updates (progress bars, data streaming).

**Flow**:
1. Client sends request
2. Server sends ACK immediately
3. Server sends multiple updates
4. Server sends final result with `stop: true`
5. Client receives all updates + final

**Code Example (Server)**:
```cpp
// Register ASYNC_STREAM method
remote.bindAsync("streamData", [](fl::ResponseSend& response, const fl::json& params) {
    // The ACK was already sent
    int count = params[0].as_int().value_or(0);
    for (int i = 0; i < count; i++) {
        response.sendUpdate(i);   // Send update
    }
    response.sendFinal(count);    // Send final with "stop": true
}, fl::RpcMode::ASYNC_STREAM);
```

**Code Example (Client - Python)**, using `call()` from Quick Start:
```python
response = call("streamData", [5], 3)
for chunk in response.iter_content(chunk_size=None):
    result = json.loads(chunk).get("result")
    if not isinstance(result, dict):
        continue
    if "update" in result:
        print("Update:", result["update"])
    elif result.get("stop"):
        print("Final result:", result["value"])
        break
```

**Protocol**:
```
Client → Server: {"jsonrpc":"2.0","method":"streamData","params":[5],"id":3}
Server → Client: {"jsonrpc":"2.0","id":3,"result":{"acknowledged":true}}
Server → Client: {"jsonrpc":"2.0","result":{"update":0},"id":3}
...
Server → Client: {"jsonrpc":"2.0","result":{"update":4},"id":3}
Server → Client: {"jsonrpc":"2.0","result":{"value":5,"stop":true},"id":3}
```

---

## Advanced Topics

### Connection Management

#### Detecting Connection State

```cpp
auto transport = fl::make_shared<fl::net::http::HttpStreamServer>(8080);

transport->setOnConnect([]() {
    Serial.println("Connected");  // on a server: the listener is running
    // Optional: reset state, etc.
});

transport->setOnDisconnect([]() {
    Serial.println("Disconnected");  // on a server: the listener stopped
    // Optional: save state, clean up resources, etc.
});

void loop() {
    transport->acceptClients();
    transport->update(millis());

    if (transport->isConnected()) {
        // Process normally
        remote.update(millis());
    } else {
        // The listener stopped: show it on the LEDs, then restart
        FastLED.showColor(CRGB::Red);
        transport->update(millis());  // must see the stop before connect()
        transport->connect();
    }
}
```

#### Manual Connection Control

```cpp
// Server: disconnect all clients and stop listening
transport->disconnect();

// Client: disconnect and reconnect
transport->disconnect();
delay(1000);
transport->connect();
```

---

### Error Handling

#### Connection Errors

```cpp
auto transport = fl::make_shared<fl::net::http::HttpStreamClient>("localhost", 8080);

if (!transport->connect()) {
    Serial.println("Failed to connect to server");
    // Retry logic or fallback behavior
}

transport->setOnDisconnect([]() {
    Serial.println("Connection lost");
});
```

#### RPC Errors

HTTP transport preserves JSON-RPC 2.0 error responses:

```cpp
// Server: method not found (automatic)
// Client sends: {"jsonrpc":"2.0","method":"unknown","params":[],"id":1}
// Server responds: {"jsonrpc":"2.0","error":{"code":-32601,"message":"Method not found"},"id":1}

// Server: application error. The return value of bind() is always placed in
// "result", so report failures inside it.
remote.bind("divide", [](int a, int b) -> fl::json {
    fl::json out = fl::json::object();
    if (b == 0) {
        out.set("error", "Division by zero");
    } else {
        out.set("value", a / b);
    }
    return out;
});
```

#### Timeout Handling

```cpp
// Configure timeout
transport->setTimeout(60000);  // 60 seconds

// Timeout is detected in transport->update()
// Triggers onDisconnect callback automatically
transport->setOnDisconnect([]() {
    Serial.println("Connection timeout detected");
});
```

---

### Reconnection Strategies

#### Default Behavior
- `HttpStreamClient` does not re-open its socket after a disconnect
- `HttpStreamServer` does not restart its listener. When no data arrives within the
  timeout (60 seconds by default), `update()` drops all clients and stops
  listening, and the sketch must call `connect()` again
- `HttpConnection` computes an exponential backoff delay (1s up to 30s), but it
  does no I/O itself

#### Server Restart Logic

Call `update()` once after the listener stops and before `connect()`. Without it
the transport never notices the stop, keeps its old receive time, and shuts the
new listener down on the next `update()`.

```cpp
void loop() {
    transport->acceptClients();
    transport->update(millis());
    remote.update(millis());

    if (!transport->isConnected()) {
        transport->update(millis());  // registers the stop, runs onDisconnect
        transport->connect();         // listen again
    }
}
```

#### Client Reconnection Logic

```cpp
uint32_t lastAttempt = 0;

void loop() {
    uint32_t now = millis();
    if (!transport->isConnected() && now - lastAttempt > 2000) {
        lastAttempt = now;
        transport->update(now);  // registers the disconnect before reconnecting
        transport->connect();
    }
    transport->update(now);
    remote.update(now);
}
```

---

### Performance Tuning

#### Reducing Latency

```cpp
// Reduce heartbeat interval (more frequent keepalives)
transport->setHeartbeatInterval(10000);  // 10 seconds

// Reduce timeout (faster failure detection)
transport->setTimeout(20000);  // 20 seconds
```

#### Reducing Bandwidth

```cpp
// Increase heartbeat interval (fewer keepalive messages)
transport->setHeartbeatInterval(120000);  // 2 minutes

// Increase timeout (tolerate longer idle periods)
transport->setTimeout(240000);  // 4 minutes
```

#### Multiple Clients (Server Only)

```cpp
// HttpStreamServer automatically handles multiple clients
auto transport = fl::make_shared<fl::net::http::HttpStreamServer>(8080);

// Responses are broadcast to ALL connected clients
// Each client receives all RPC responses

// To send to specific client, use custom routing:
remote.bind("broadcast", [](const fl::json& message) {
    // All clients receive this response
    return message;
});
```

---

## Troubleshooting

### Connection Failures

**Symptom**: Client cannot connect to server.

**Checklist**:
- [ ] Server is running (`transport->connect()` called in `setup()`)
- [ ] Port number matches (client and server use same port)
- [ ] Firewall allows connections on the port
- [ ] Server is listening on correct network interface
- [ ] Client hostname/IP is correct (use `localhost` for same machine)

**Debug**:
```cpp
// Server
auto transport = fl::make_shared<fl::net::http::HttpStreamServer>(8080);
if (!transport->connect()) {
    Serial.println("Failed to start server on port 8080");
    Serial.println("Check: port already in use, firewall, permissions");
}

// Client
auto transport = fl::make_shared<fl::net::http::HttpStreamClient>("localhost", 8080);
transport->setOnConnect([]() { Serial.println("Connected!"); });
transport->setOnDisconnect([]() { Serial.println("Disconnected!"); });
```

---

### Timeout Issues

**Symptom**: Connection drops after idle period.

**Cause**: Timeout is shorter than heartbeat interval.

**Fix**: Ensure timeout is at least 2x heartbeat interval.

```cpp
// WRONG: timeout < heartbeat
transport->setHeartbeatInterval(60000);  // 60s
transport->setTimeout(30000);            // 30s (too short!)

// CORRECT: timeout ≥ 2x heartbeat
transport->setHeartbeatInterval(60000);  // 60s
transport->setTimeout(120000);           // 120s (safe)
```

---

### Heartbeat Not Working

**Symptom**: Connection drops even though both sides are active.

**Checklist**:
- [ ] `transport->update(millis())` called in `loop()` (and, on a server, `transport->acceptClients()`)
- [ ] Heartbeat interval is reasonable (not too short or too long)
- [ ] Timeout is longer than heartbeat interval
- [ ] Network is stable (no packet loss)

**Debug**:
```cpp
// Add logging to track heartbeat
transport->setOnConnect([]() {
    Serial.printf("Connected, heartbeat every %d ms\n",
                  transport->getHeartbeatInterval());
});

// Monitor heartbeat in update loop
uint32_t lastHeartbeat = 0;
void loop() {
    uint32_t now = millis();
    transport->update(now);

    if (now - lastHeartbeat > transport->getHeartbeatInterval()) {
        Serial.println("Heartbeat sent");
        lastHeartbeat = now;
    }

    remote.update(now);
}
```

---

### Port Binding Errors

**Symptom**: Server fails to start with "address already in use" error.

**Cause**: Port is already bound by another process.

**Fix**:
1. Kill existing process using the port:
   ```bash
   # Linux/macOS
   lsof -ti:8080 | xargs kill -9

   # Windows
   netstat -ano | findstr :8080
   taskkill /PID <PID> /F
   ```

2. Use a different port:
   ```cpp
   auto transport = fl::make_shared<fl::net::http::HttpStreamServer>(8081);  // Use 8081 instead
   ```

3. Add error handling:
   ```cpp
   auto transport = fl::make_shared<fl::net::http::HttpStreamServer>(8080);
   if (!transport->connect()) {
       Serial.println("Port 8080 in use, trying 8081...");
       transport = fl::make_shared<fl::net::http::HttpStreamServer>(8081);
       transport->connect();
   }
   ```

---

### Chunked Encoding Errors

**Symptom**: Malformed chunk size or invalid chunk data.

**Cause**: Client or server not following HTTP/1.1 chunked encoding spec.

**Fix**: Ensure clients send the `Transfer-Encoding: chunked` header and a
chunk-encoded body. The [Client Setup](#client-setup-pythoncurl) examples
do both: curl does it when given the header, and Python `requests` does it when
`data=` is an iterator (passing `json=` sends `Content-Length` instead, which the
server rejects).

---

### Memory Leaks

**Symptom**: Memory usage grows over time.

**Cause**: Shared pointers not cleaned up, or circular references.

**Fix**: Use weak pointers and ensure proper cleanup:

```cpp
// WRONG: Circular reference
auto transport = fl::make_shared<fl::net::http::HttpStreamServer>(8080);
auto remote = fl::make_shared<fl::Remote>(...);
transport->setOnConnect([remote]() {  // Captures shared_ptr, circular ref
    remote->update(0);
});

// CORRECT: Use weak_ptr or raw pointer
auto transport = fl::make_shared<fl::net::http::HttpStreamServer>(8080);
fl::Remote remote(...);
transport->setOnConnect([&remote]() {  // Captures by reference, no circular ref
    remote.update(0);
});
```

**Debug**: Use AddressSanitizer (ASAN) to detect leaks:

```bash
bash test --debug --cpp stream_server  # Runs with ASAN enabled
```

---

## See Also

- [Protocol Specification](../src/fl/stl/asio/http/PROTOCOL.md) - Detailed HTTP streaming RPC protocol
- [Architecture Document](../src/fl/remote/ARCHITECTURE.md) - fl::Remote architecture overview
- [RpcServer Example](../examples/Asio/RpcServer/RpcServer.ino) - Complete server example
- [RpcClient Example](../examples/Asio/RpcClient/RpcClient.ino) - Complete client example
- [RpcBidirectional Example](../examples/Asio/RpcBidirectional/RpcBidirectional.ino) - Bidirectional example

---

## Feedback and Contributions

Found an issue or have a question? Please file an issue at:
- https://github.com/FastLED/FastLED/issues

Contributions welcome! See CONTRIBUTING.md for guidelines.
