# FastLED ↔ Asio Compatibility Layer

FastLED's networking types are designed to be portable to/from Boost.Asio code.
The `fl::asio::ip::tcp` socket and acceptor exist only when `FASTLED_HAS_NETWORKING` is defined.
This document maps Asio concepts to their FastLED equivalents.

## Type Mapping

| Asio | FastLED | Header |
|------|---------|--------|
| `boost::asio::ip::tcp::socket` | `fl::asio::ip::tcp::socket` | `fl/stl/asio/ip/tcp.h` |
| `boost::asio::ip::tcp::acceptor` | `fl::asio::ip::tcp::acceptor` | `fl/stl/asio/ip/tcp.h` |
| `boost::asio::ip::tcp::endpoint` | `fl::asio::ip::tcp::endpoint` | `fl/stl/asio/ip/tcp.h` |
| `boost::asio::mutable_buffer` | `fl::span<u8>` | `fl/stl/span.h` |
| `boost::asio::const_buffer` | `fl::span<const u8>` | `fl/stl/span.h` |
| `boost::system::error_code` | `fl::asio::error_code` | `fl/stl/asio/error_code.h` |
| `boost::system::errc` | `fl::asio::errc` | `fl/stl/asio/error_code.h` |

## Operation Mapping

| Asio | FastLED |
|------|---------|
| `io_context::run()` | call `fl::task::run()` repeatedly |
| `io_context::poll()` | `fl::task::run(0)` |
| `socket.connect(ep)` | `socket.connect(ep)` |
| `socket.close()` | `socket.close()` |
| `socket.shutdown()` | `socket.shutdown()` |
| `read_some(buf, ec)` | `socket.read_some(buf, ec)` |
| `write_some(buf, ec)` | `socket.write_some(buf, ec)` |
| `async_read(s, buf, handler)` | `s.async_read_some(buf, handler)` |
| `async_write(s, buf, handler)` | `s.async_write_some(buf, handler)` |
| `async_connect(s, ep, handler)` | `s.async_connect(ep, handler)` |
| `acceptor.open(ep)` | `acceptor.open(port)` |
| `acceptor.listen(backlog)` | `acceptor.listen(backlog)` |
| `acceptor.accept(peer)` | `acceptor.accept(peer)` |

### `async_*` methods are not asynchronous yet

The `async_*` methods have Asio's signatures but not its behavior. Each one makes a single synchronous call and runs the handler before it returns. Nothing is queued, and `fl::task::run()` does not drive them.

- **`async_read_some`, `async_write_some`, `async_accept`**: do not wait. If the socket is not ready, the handler gets `errc::would_block` at once, where Asio would wait for readiness. Call again later to retry.
- **`async_connect`**: blocks the caller through DNS lookup and the TCP handshake, up to the operating system's connect timeout.
- **Partial transfers**: Asio's `async_read` and `async_write` loop until the whole buffer is transferred. These make one attempt and may transfer less, so check `bytes_transferred`.
- **Re-entrancy**: the handler runs on the caller's stack, so a handler that starts the next operation recurses.

## Completion Handler Signatures

| Asio Handler Concept | FastLED Equivalent |
|---------------------|-------------------|
| `void(error_code, size_t)` (ReadHandler/WriteHandler) | `fl::asio::io_handler` |
| `void(error_code)` (ConnectHandler/AcceptHandler) | `fl::asio::connect_handler` |

## Error Handling

```cpp
// Asio style — works identically in FastLED
fl::asio::error_code ec;
size_t n = sock.read_some(buffer, ec);
if (ec) {
    // handle error
}

// Check specific errors
if (ec.code == fl::asio::errc::would_block) { ... }
if (ec.code == fl::asio::errc::eof) { ... }

// Convert to/from fl::task::Error
fl::task::Error err = ec.to_error();
fl::asio::error_code ec2 = fl::asio::error_code::from_error(err);
```

## What's NOT Ported (By Design)

- **No `io_context`** — `fl::task::run()` (executor + scheduler) fills this role
- **No completion tokens** — Template metaprogramming too heavy for embedded
- **No strand** — FastLED is single-threaded per task
- **No SSL/TLS** — Out of scope
- **No UDP** — TCP only (for now)
- **No scatter/gather I/O** — Single-buffer operations only
