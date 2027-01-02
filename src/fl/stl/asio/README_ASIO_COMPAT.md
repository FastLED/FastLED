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
| `acceptor.open(ep)` | `acceptor.open(port)` |
| `acceptor.listen(backlog)` | `acceptor.listen(backlog)` |
| `acceptor.accept(peer)` | `acceptor.accept(peer)` |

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

- **No `async_*` operations**: poll instead. `read_some`, `write_some` and `accept` return `errc::would_block` at once when the socket is not ready, so call them again later, for example from an `fl::task::every_ms()` task. `connect` blocks through DNS lookup and the TCP handshake. For HTTP requests that do not block, use `fl::net::http::fetch_get()`.
- **No `io_context`** — `fl::task::run()` (executor + scheduler) fills this role
- **No completion tokens** — Template metaprogramming too heavy for embedded
- **No strand** — FastLED is single-threaded per task
- **No SSL/TLS** — Out of scope
- **No UDP** — TCP only (for now)
- **No scatter/gather I/O** — Single-buffer operations only
