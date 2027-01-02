#pragma once

/// @file fl/net/http.h
/// @brief fl::net::http: High-level HTTP client and server facade
///
/// Re-exports existing fetch client and HTTP server types under a unified
/// namespace. Native fetch uses verified TLS for https:// and scheme-less
/// URLs. It requires a system OpenSSL 3 or 1.1 runtime and a trusted CA store.
/// There is no cleartext fallback or certificate-check bypass. Explicit
/// http:// remains available. Other schemes are rejected and native fetch
/// follows no redirects. TLS negotiation and I/O progress on update().
/// FetchOptions::timeout() bounds the whole native request, defaulting to 5 s.
/// Native chunked response bodies are decoded. Windows HTTPS currently fails
/// with an OpenSSL availability error; a Schannel backend is not implemented.
/// Browser fetch uses the browser's TLS support. ESP32 fetch checks
/// certificates against the SDK's bundle and needs the clock to be set first;
/// call fl::task::run() from loop() so results arrive. ESP32-P4, ESP32-H2,
/// ESP32 builds on ESP-IDF 6, and other embedded targets answer 501. Sketches
/// that never call fetch do not link any of it.
///
/// @code
/// #include "fl/net/http.h"
///
/// // Client
/// fl::net::http::fetch_get("http://example.com")
///     .then([](const fl::net::http::Response& r) { ... });
///
/// // Server
/// fl::net::http::Server srv;
/// srv.get("/", [](const fl::net::http::Request& req) {
///     return fl::net::http::ServerResponse::ok("Hello");
/// });
/// srv.start(8080);
/// @endcode

// Client types
#include "fl/net/http/fetch.h"          // IWYU pragma: export

// Server types
#include "fl/stl/asio/http/server.h"    // IWYU pragma: export

// Stream transport types
#include "fl/net/http/stream_client.h"  // IWYU pragma: export
#include "fl/net/http/stream_server.h"  // IWYU pragma: export

// Note: fl::asio::http::Server, Request, Response live in fl/stl/asio/http/server.h
// and will eventually migrate to fl::net::http.

// No aliases needed - types are already PascalCase in fl::net::http::
