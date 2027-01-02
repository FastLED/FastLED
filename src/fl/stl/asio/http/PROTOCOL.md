# HTTP Streaming RPC Protocol Specification

## Overview

This document specifies the protocol for JSON-RPC 2.0 communication over HTTP/1.1 with chunked transfer encoding. The protocol supports three RPC modes (SYNC, ASYNC, ASYNC_STREAM) with long-lived, bidirectional streaming connections.

## Protocol Version

- **JSON-RPC**: 2.0 envelopes (subset, see [Compliance](#compliance-checklist))
- **HTTP**: 1.1
- **Transfer Encoding**: chunked (bidirectional streaming)
- **Connection**: keep-alive (persistent connections)

---

## HTTP Request Format (Client → Server)

All RPC requests are sent as HTTP POST to the `/rpc` endpoint:

```http
POST /rpc HTTP/1.1
Host: <server-address>
Content-Type: application/json
Transfer-Encoding: chunked
Connection: keep-alive

<chunk-size-hex>\r\n
<json-rpc-request>\r\n
<chunk-size-hex>\r\n
<json-rpc-request>\r\n
...
```

The connection stays open; one JSON message is sent per chunk.

### Headers

| Header | Value | Required | Description |
|--------|-------|----------|-------------|
| `Content-Type` | `application/json` | Yes | JSON-RPC payload |
| `Transfer-Encoding` | `chunked` | Yes | Enables streaming |
| `Connection` | `keep-alive` | No | Persistent connection |
| `Host` | `<server:port>` | No | Server address |

The FastLED server rejects a connection unless the request line is `POST /rpc` and both `Content-Type: application/json` and `Transfer-Encoding: chunked` are present.

### JSON-RPC Request Format

Follows [JSON-RPC 2.0 specification](https://www.jsonrpc.org/specification):

```json
{
  "jsonrpc": "2.0",
  "method": "<method-name>",
  "params": <params-array>,
  "id": <request-id>
}
```

**Fields**:
- `jsonrpc` (string, required): Must be `"2.0"`
- `method` (string, required): RPC method name
- `params` (array): Positional method parameters. Objects are rejected with `-32602`
- `id` (number/string/null, required): Request identifier
  - `null` for notifications (no response expected)
  - Non-null for requests requiring response

---

## HTTP Response Format (Server → Client)

All RPC responses are sent over a single long-lived HTTP response with chunked encoding:

```http
HTTP/1.1 200 OK
Content-Type: application/json
Transfer-Encoding: chunked
Connection: keep-alive

<chunk-size-hex>\r\n
<json-rpc-response>\r\n
<chunk-size-hex>\r\n
<json-rpc-response>\r\n
...
```

### Headers

| Header | Value | Required | Description |
|--------|-------|----------|-------------|
| `Content-Type` | `application/json` | Yes | JSON-RPC payload |
| `Transfer-Encoding` | `chunked` | Yes | Enables streaming |
| `Connection` | `keep-alive` | Yes | Persistent connection |

### JSON-RPC Response Format

#### Success Response

```json
{
  "jsonrpc": "2.0",
  "result": <result-value>,
  "id": <request-id>
}
```

#### Error Response

```json
{
  "jsonrpc": "2.0",
  "error": {
    "code": <error-code>,
    "message": "<error-message>",
    "data": <optional-error-data>
  },
  "id": <request-id>
}
```

**Standard Error Codes** (JSON-RPC 2.0):
- `-32700`: Parse error (invalid JSON)
- `-32600`: Invalid request (invalid JSON-RPC structure)
- `-32601`: Method not found
- `-32602`: Invalid params
- `-32603`: Internal error
- `-32000` to `-32099`: Server-defined errors

The FastLED server emits `-32600`, `-32601`, `-32602` and `-32603`. It does not send a `-32700` parse error; unparseable chunks are dropped.

---

## RPC Modes

### SYNC Mode (Immediate Response)

**Behavior**: Server processes request and returns result immediately.

**Request Example**:
```http
POST /rpc HTTP/1.1
Host: localhost:8080
Content-Type: application/json
Transfer-Encoding: chunked
Connection: keep-alive

36\r\n
{"jsonrpc":"2.0","method":"add","params":[1,2],"id":1}\r\n
```

**Response Example**:
```http
HTTP/1.1 200 OK
Content-Type: application/json
Transfer-Encoding: chunked
Connection: keep-alive

23\r\n
{"jsonrpc":"2.0","result":3,"id":1}\r\n
```

**Flow Diagram**:
```
Client                Server
  |                     |
  |---Request---------->|
  |                     | Process
  |<--Result------------|
  |                     |
```

---

### ASYNC Mode (ACK + Later Result)

**Behavior**: Server sends immediate ACK, then processes request and sends result later. The server framework sends the ACK itself when the request has an `id`.

**Request Example**:
```http
POST /rpc HTTP/1.1
Host: localhost:8080
Content-Type: application/json
Transfer-Encoding: chunked
Connection: keep-alive

38\r\n
{"jsonrpc":"2.0","method":"longTask","params":[],"id":2}\r\n
```

**Response Example**:
```http
HTTP/1.1 200 OK
Content-Type: application/json
Transfer-Encoding: chunked
Connection: keep-alive

37\r\n
{"jsonrpc":"2.0","id":2,"result":{"acknowledged":true}}\r\n
2E\r\n
{"jsonrpc":"2.0","result":{"value":42},"id":2}\r\n
```

**ACK Object** (the `result` of the first message):
```json
{"acknowledged": true}
```

**Result Object**: any JSON value chosen by the method.

**Flow Diagram**:
```
Client                Server
  |                     |
  |---Request---------->|
  |<--ACK---------------|
  |                     | Process (async)
  |<--Result------------|
  |                     |
```

---

### ASYNC_STREAM Mode (ACK + Updates + Final)

**Behavior**: Server sends immediate ACK, then streams multiple updates, and finally sends result with `stop` marker.

**Request Example**:
```http
POST /rpc HTTP/1.1
Host: localhost:8080
Content-Type: application/json
Transfer-Encoding: chunked
Connection: keep-alive

3A\r\n
{"jsonrpc":"2.0","method":"streamData","params":[],"id":3}\r\n
```

**Response Example**:
```http
HTTP/1.1 200 OK
Content-Type: application/json
Transfer-Encoding: chunked
Connection: keep-alive

37\r\n
{"jsonrpc":"2.0","id":3,"result":{"acknowledged":true}}\r\n
2F\r\n
{"jsonrpc":"2.0","result":{"update":10},"id":3}\r\n
2F\r\n
{"jsonrpc":"2.0","result":{"update":20},"id":3}\r\n
3B\r\n
{"jsonrpc":"2.0","result":{"value":100,"stop":true},"id":3}\r\n
```

**ACK Object**:
```json
{"acknowledged": true}
```

**Update Object** (sent 0+ times):
```json
{"update": <progress-value>}
```

**Final Object** (sent exactly once):
```json
{"value": <final-result>, "stop": true}
```

**Flow Diagram**:
```
Client                Server
  |                     |
  |---Request---------->|
  |<--ACK---------------|
  |                     | Process (streaming)
  |<--Update------------|
  |<--Update------------|
  |<--Update------------|
  |<--Final+Stop--------|
  |                     |
```

**IMPORTANT**: The `stop` marker MUST be present in the final response to indicate end of stream.

---

## Heartbeat Protocol

To prevent connection timeouts and detect dead connections, both client and server send periodic heartbeat messages.

### Ping (Request)

Sent by either party to check connection liveness:

```json
{"jsonrpc":"2.0","method":"rpc.ping","id":null}
```

**Notes**:
- `id` is `null` (notification, no response required if unimplemented)
- Method name `rpc.ping` is reserved for heartbeat

### Pong (Response)

No pong is sent. The FastLED transport consumes `rpc.ping` messages and treats any received message as proof of liveness.

### Heartbeat Timing

**Default Configuration**:
- **Heartbeat Interval**: 30 seconds
- **Timeout**: 60 seconds (2x heartbeat interval)
- **Reconnect on Timeout**: Yes (required of clients; see the FastLED note under [Reconnection](#reconnection))

**Behavior**:
1. Client/Server sends ping every 30 seconds if no other message was written
2. If no data received for 60 seconds, connection is considered dead
3. Client attempts reconnection with exponential backoff

---

## Connection Lifecycle

### Initial Connection

```
Client                Server
  |                     |
  |---TCP Connect------>|
  |<--TCP Accept--------|
  |                     |
  |---HTTP POST /rpc--->|
  |<--HTTP 200 OK-------|
  |                     |
  | (connection established, streaming begins)
```

### Normal Operation

```
Client                Server
  |<====Requests=======>|
  |<====Responses=======|
  |<====Heartbeats======|
  | (bidirectional streaming)
```

### Reconnection

**Trigger**: Connection lost (timeout, network error, server restart)

**FastLED implementation note**: `HttpStreamClient` does not yet reconnect by itself; the sketch must call `connect()` again. `HttpStreamServer` stops listening after a receive timeout and does not restart by itself either; see the [server example](#server) below. The backoff schedule below is what this specification asks of a client.

**Exponential Backoff**:
- Attempt 1: 1 second delay
- Attempt 2: 2 seconds delay
- Attempt 3: 4 seconds delay
- Attempt 4: 8 seconds delay
- Attempt 5+: 30 seconds delay (max)

**Flow**:
```
Client                Server
  |                     |
  | (connection lost)   X
  |                     |
  | (wait 1s)           |
  |---Reconnect-------->|
  | (failed)            X
  |                     |
  | (wait 2s)           |
  |---Reconnect-------->|
  |<--Connected---------|
  |                     |
  | (streaming resumes) |
```

**Max Reconnection Attempts**: Configurable (default: unlimited)

---

## Error Handling

### Connection Errors

**Scenarios**:
- TCP connection refused
- DNS resolution failure
- Network timeout

**Client Behavior**:
- Log error
- Attempt reconnection with exponential backoff
- Fire `onDisconnect()` callback

### HTTP Errors

**Non-200 Status Codes**:
- `4xx` (Client Error): Log and report to user
- `5xx` (Server Error): Log and attempt reconnection
- Other: Treat as connection error

**Malformed HTTP**:
- Invalid status line
- Missing required headers
- Invalid chunked encoding

**Client Behavior**:
- Close connection
- Attempt reconnection

### JSON-RPC Errors

**Parse Errors** (-32700):
```json
{
  "jsonrpc": "2.0",
  "error": {
    "code": -32700,
    "message": "Parse error",
    "data": "Invalid JSON at position 42"
  },
  "id": null
}
```

**Method Not Found** (-32601):
```json
{
  "jsonrpc": "2.0",
  "error": {
    "code": -32601,
    "message": "Method not found: add"
  },
  "id": 1
}
```

**Invalid Params** (-32602):
```json
{
  "jsonrpc": "2.0",
  "error": {
    "code": -32602,
    "message": "Invalid params: <detail>"
  },
  "id": 1
}
```

FastLED error objects carry `code` and `message`; the detail is part of `message`.

---

## Security Considerations

### Transport Security

**Production Deployments SHOULD**:
- Use HTTPS (TLS/SSL) for all connections
- Validate server certificates
- Use mutual TLS for client authentication

**This Specification**:
- Describes HTTP (not HTTPS) for simplicity
- The FastLED implementation does not support HTTPS

### Authentication

**Not Specified**: This protocol does not define authentication mechanisms.

**Recommendations**:
- Use HTTP Basic Auth for simple scenarios
- Use OAuth 2.0 for production systems
- Use API keys in custom headers
- Implement JSON-RPC method-level authorization

### Rate Limiting

**Not Specified**: This protocol does not define rate limiting.

**Recommendations**:
- Implement server-side rate limiting per client IP
- Use HTTP 429 (Too Many Requests) status code
- Include `Retry-After` header with backoff time

---

## Implementation Requirements

### Client Requirements

**MUST**:
- Send HTTP POST to `/rpc` endpoint
- Include required headers (`Content-Type`, `Transfer-Encoding`, `Connection`)
- Use chunked encoding for requests
- Parse chunked encoding in responses
- Implement heartbeat (ping)
- Implement reconnection with exponential backoff
- Handle all three RPC modes (SYNC, ASYNC, ASYNC_STREAM)

**SHOULD**:
- Implement timeout detection (default 60s)
- Log connection state changes
- Provide connection state callbacks (`onConnect`, `onDisconnect`)

**MAY**:
- Implement custom heartbeat intervals
- Implement max reconnection attempts limit

### Server Requirements

**MUST**:
- Accept HTTP POST on `/rpc` endpoint
- Parse chunked encoding in requests
- Send chunked encoding in responses
- Support all three RPC modes (SYNC, ASYNC, ASYNC_STREAM)
- Send proper JSON-RPC error responses
- Handle multiple concurrent clients

**SHOULD**:
- Implement heartbeat timeout detection
- Close idle connections after timeout
- Log client connections/disconnections
- Implement graceful shutdown (close all connections)

**MAY**:
- Implement `rpc.ping` method (respond to heartbeat)
- Implement rate limiting per client

---

## Example Implementations

These use the FastLED classes in namespace `fl::net::http` (host/native builds with `FASTLED_HAS_NETWORKING`). Complete sketches are in `examples/Asio/`.

### Client

```cpp
#include <FastLED.h>
#include "fl/net/http/stream_client.h"

fl::net::http::HttpStreamClient client("localhost", 8080);

void setup() {
    client.connect();

    // SYNC and ASYNC: the ACK is consumed internally; `then` receives the full response
    fl::json params = fl::json::array();
    params.push_back(1);
    params.push_back(2);
    client.rpc("add", params).then([](const fl::json& response) {
        // {"jsonrpc":"2.0","result":3,"id":1}
    });

    // ASYNC_STREAM: onData receives each update, then receives the final value
    client.rpcStream("streamData", fl::json::array())
        .onData([](const fl::json& update) {})
        .then([](const fl::json& value) {});
}

void loop() {
    client.update(millis());
}
```

### Server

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
        send.send(fl::json(42));  // the ACK was already sent
    }, fl::RpcMode::ASYNC);

    remote.bindAsync("streamData", [](fl::ResponseSend& send, const fl::json& params) {
        for (int i = 0; i < 10; i++) {
            send.sendUpdate(fl::json(i * 10));
        }
        send.sendFinal(fl::json(100));
    }, fl::RpcMode::ASYNC_STREAM);

    server.connect();  // start listening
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

`ResponseSend` only lives for the duration of the callback. To reply later, use `remote.sendAsyncResponse()`, `remote.sendStreamUpdate()` or `remote.sendStreamFinal()` with the method name.

---

## Protocol Extensions

### Batch Requests (not implemented)

FastLED does not support batch requests. In JSON-RPC 2.0, multiple requests in single HTTP POST:

**Request**:
```json
[
  {"jsonrpc":"2.0","method":"add","params":[1,2],"id":1},
  {"jsonrpc":"2.0","method":"subtract","params":[5,3],"id":2}
]
```

**Response**:
```json
[
  {"jsonrpc":"2.0","result":3,"id":1},
  {"jsonrpc":"2.0","result":2,"id":2}
]
```

### Notifications (No Response)

Request with `id: null`:

**Request**:
```json
{"jsonrpc":"2.0","method":"log","params":["Hello"],"id":null}
```

**Response**: JSON-RPC 2.0 expects none. FastLED does not currently suppress the response for a request with `id: null`.

---

## Compliance Checklist

### JSON-RPC 2.0 Compliance

- [x] Support `jsonrpc: "2.0"` field in all requests/responses
- [x] Support `method` field in requests
- [x] Support `params` field (array only)
- [x] Support `id` field (number, string, or null)
- [x] Support `result` field in success responses
- [x] Support `error` field in error responses
- [ ] Support all standard error codes (`-32700` parse error is not sent)
- [ ] Support notifications (`id: null`)
- [ ] Support batch requests (optional)

### HTTP/1.1 Compliance

- [x] Support HTTP POST method
- [x] Support required headers (Content-Type, Transfer-Encoding, Connection)
- [x] Support chunked transfer encoding (read and write)
- [x] Support keep-alive connections
- [ ] Support HTTP error statuses (bad requests are disconnected)

### Custom Features

- [x] SYNC mode (immediate response)
- [x] ASYNC mode (ACK + later result)
- [x] ASYNC_STREAM mode (ACK + updates + final)
- [x] Heartbeat protocol (ping)
- [ ] Reconnection with exponential backoff (`HttpStreamClient` does not reconnect by itself)
- [x] Connection timeout detection

---

## References

- [JSON-RPC 2.0 Specification](https://www.jsonrpc.org/specification)
- [HTTP/1.1 Specification (RFC 7230)](https://datatracker.ietf.org/doc/html/rfc7230)
- [Chunked Transfer Encoding (RFC 7230 Section 4.1)](https://datatracker.ietf.org/doc/html/rfc7230#section-4.1)

---

## Changelog

- **2026-02-16**: Initial protocol specification (v1.0)
